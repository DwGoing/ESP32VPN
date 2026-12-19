#include "usb_gadget.h"
#include "usb_address.h"
#include "tusb_conf.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_private/usb_phy.h"
#include "soc/rtc_cntl_reg.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_net.h"
#include "esp_netif_net_stack.h"
#include "dhcpserver/dhcpserver.h"
#include "dhcpserver/dhcpserver_options.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdio.h>

#ifndef CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
#error "Enable CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF to isolate STA DHCP DNS"
#endif
#ifndef CONFIG_LWIP_DHCPS
#error "Enable CONFIG_LWIP_DHCPS to serve DHCP on USB NCM"
#endif
#ifdef CONFIG_LWIP_DHCPS_ADD_DNS
#error "Disable CONFIG_LWIP_DHCPS_ADD_DNS so USB DHCP offers omit DNS"
#endif

static const char *TAG = "usbncm";
static esp_netif_t *usb;
static dhcps_t *usb_dhcps;
// TinyUSB RNDIS (ECM/RNDIS mode) requires this client-provided array (net_device.h).
uint8_t tud_network_mac_address[6];

#if !CFG_TUD_NCM
// usb_descriptors.c only ships tusb_get_mac_string_id() in NCM mode, but the wrapper's
// net glue calls it. ECM/RNDIS descriptors reference no MAC string, so reuse the serial
// slot (index 3, STRID_SERIAL): it stays unreferenced by the net path and merely makes
// the board's USB serial string show its MAC instead of the placeholder.
uint8_t tusb_get_mac_string_id(void) { return 3; }
#endif
static atomic_bool download;

bool usb_gadget_link(void)
{
    return tud_mounted();
}

bool usb_gadget_ip(char *out, size_t size)
{
    if (!out || !size) return false;
    out[0] = 0;
    esp_netif_ip_info_t ip = {0};
    if (!usb || esp_netif_get_ip_info(usb, &ip) != ESP_OK || !ip.ip.addr) return false;
    int n = snprintf(out, size, IPSTR, IP2STR(&ip.ip));
    return n > 0 && (size_t)n < size;
}

bool usb_gadget_uplink(struct ifreq *iface)
{
    return usb && usb_gadget_link() && esp_netif_get_default_netif() == usb &&
           esp_netif_get_netif_impl_name(usb, iface->ifr_name) == ESP_OK;
}

static esp_err_t transmit(void *ctx, void *buffer, size_t len)
{
    return tinyusb_net_send_sync(buffer, len, NULL, pdMS_TO_TICKS(100));
}

static void release_rx(void *ctx, void *buffer)
{
    free(buffer);
}

static esp_err_t receive(void *buffer, uint16_t len, void *ctx)
{
    // TinyUSB recycles the NTB on return. esp_netif owns the copy until pbuf release.
    if (len < 14 || len > 1518) return ESP_ERR_INVALID_SIZE;
    // A full scaled receive window must not exhaust internal DMA memory.
    void *copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, buffer, len);
    return esp_netif_receive(ctx, copy, len, copy);
}

static void line_coding(int itf, cdcacm_event_t *event)
{
    if (event->line_coding_changed_data.p_line_coding->bit_rate == 1200)
        atomic_store(&download, true);
}

static esp_err_t start_usb_dhcps(void *ctx);

static void link_task(void *arg)
{
    unsigned ticks = 0;
    for (;;) {
        if (atomic_load(&download)) {
            // Finish the control transfer, then return the shared PHY to Serial/JTAG.
            vTaskDelay(pdMS_TO_TICKS(100));
            tinyusb_console_deinit(TINYUSB_CDC_ACM_0);
            tud_disconnect();
            vTaskDelay(pdMS_TO_TICKS(300));
            if (tinyusb_driver_uninstall() == ESP_OK) {
                usb_phy_handle_t phy;
                const usb_phy_config_t cfg = {
                    .controller = USB_PHY_CTRL_SERIAL_JTAG, .target = USB_PHY_TARGET_INT,
                };
                usb_new_phy(&cfg, &phy);
            }
            REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
            esp_restart();
        }
        if (usb_gadget_link() && ++ticks % 20 == 0) {
            esp_netif_ip_info_t ip = {0};
            esp_netif_get_ip_info(usb, &ip);
            ESP_LOGI(TAG, "static ip=" IPSTR " gw=" IPSTR " default=%d",
                     IP2STR(&ip.ip), IP2STR(&ip.gw), esp_netif_get_default_netif() == usb);
            if (!usb_dhcps) {
                // Boot-time start races the host bringing the link up (ECM links later than
                // NCM); retry on the 2 s log cadence until the server sticks.
                esp_err_t rc = esp_netif_tcpip_exec(start_usb_dhcps, usb);
                if (rc != ESP_OK)
                    ESP_LOGW(TAG, "usb dhcps retry: %s", esp_err_to_name(rc));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void usb_dhcps_cb(void *arg, u8_t ip[4], u8_t mac[6])
{
    (void)arg;
    ESP_LOGI(TAG, "dhcp lease %u.%u.%u.%u -> %02x:%02x:%02x:%02x:%02x:%02x",
             ip[0], ip[1], ip[2], ip[3],
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

// Run lwIP dhcps directly instead of setting ESP_NETIF_DHCP_SERVER on the NCM
// netif: (1) esp_netif_set_dns_info() routes resolver writes to dhcps DNS when
// ESP_NETIF_DHCP_SERVER is set, breaking the board's own DNS on boot and STA
// reconnect; (2) esp_netif_dhcps_option() rejects single-IP pools (start >= end),
// whereas dhcps_poll_set() permits pinning .2-.2.
static esp_err_t start_usb_dhcps(void *ctx)
{
    if (usb_dhcps) return ESP_OK;  // idempotent: link_task retries until this sticks
    struct netif *netif = esp_netif_get_netif_impl(ctx);
    if (!netif || !netif_is_up(netif)) return ESP_ERR_INVALID_STATE;
    dhcps_t *dhcps = dhcps_new();
    if (!dhcps) return ESP_ERR_NO_MEM;

    dhcps_offer_t offer_off = 0;
    ip4_addr_t mask;
    IP4_ADDR(&mask, 255, 255, 255, 0);
    dhcps_lease_t lease = {.enable = true};
    IP4_ADDR(&lease.start_ip, 192, 168, 88, 2);
    IP4_ADDR(&lease.end_ip, 192, 168, 88, 2);
    ip4_addr_t server_ip = {.addr = inet_addr(USB_IP)};

    err_t err = dhcps_set_option_info(dhcps, ROUTER_SOLICITATION_ADDRESS,
                                      &offer_off, sizeof(offer_off));
    if (err == ERR_OK)
        err = dhcps_set_option_info(dhcps, DOMAIN_NAME_SERVER,
                                    &offer_off, sizeof(offer_off));
    if (err == ERR_OK)
        err = dhcps_set_option_info(dhcps, SUBNET_MASK, &mask, sizeof(mask));
    if (err == ERR_OK)
        err = dhcps_set_option_info(dhcps, REQUESTED_IP_ADDRESS,
                                    &lease, sizeof(lease));
    if (err == ERR_OK)
        err = dhcps_set_new_lease_cb(dhcps, usb_dhcps_cb, NULL);
    if (err == ERR_OK)
        err = dhcps_start(dhcps, netif, server_ip);
    if (err != ERR_OK) {
        dhcps_delete(dhcps);
        return ESP_FAIL;
    }
    usb_dhcps = dhcps;
    ESP_LOGI(TAG, "usb dhcps serving 192.168.88.2/24");
    return ESP_OK;
}

#if CONFIG_TINYUSB_NET_MODE_ECM_RNDIS
// esp_tinyusb 2.4.0 ships the ECM/RNDIS class glue but gates every net-interface
// descriptor in its table on CFG_TUD_NCM, so the wire would carry CDC alone and
// neither host binds an Ethernet adapter. Feed the composite descriptor
// ourselves: CDC-ACM console + RNDIS Ethernet (Windows binds RNDIS in-box).
enum {
    ITF_CDC = 0,
    ITF_CDC_DATA,
    ITF_RNDIS,
    ITF_RNDIS_DATA,
    ITF_NUM_TOTAL,
};
enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_CDC_INTERFACE,
    STRID_RNDIS_INTERFACE,
    USB_DESC_STR_COUNT,
};
enum {
    EPNUM_CDC_NOTIF = 1,
    EPNUM_CDC,
    EPNUM_RNDIS_NOTIF,
    EPNUM_RNDIS,
};

const char *usb_desc_strings[USB_DESC_STR_COUNT] = {
    (const char[]){0x09, 0x04},               // 0: English (US)
    CONFIG_TINYUSB_DESC_MANUFACTURER_STRING,  // 1: Manufacturer
    CONFIG_TINYUSB_DESC_PRODUCT_STRING,       // 2: Product
    CONFIG_TINYUSB_DESC_SERIAL_STRING,        // 3: Serial
    CONFIG_TINYUSB_DESC_CDC_STRING,           // 4: CDC interface
    "RNDIS Ethernet",                         // 5: RNDIS interface
};

uint8_t const usb_desc_fs_cfg[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0,
                          TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_RNDIS_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, STRID_CDC_INTERFACE, 0x80 | EPNUM_CDC_NOTIF, 8,
                       EPNUM_CDC, 0x80 | EPNUM_CDC, 64),
    TUD_RNDIS_DESCRIPTOR(ITF_RNDIS, STRID_RNDIS_INTERFACE, 0x80 | EPNUM_RNDIS_NOTIF, 8,
                         EPNUM_RNDIS, 0x80 | EPNUM_RNDIS, 64),
};
#endif // CONFIG_TINYUSB_NET_MODE_ECM_RNDIS

esp_err_t usb_gadget_start(esp_netif_t **out_netif)
{
    if (!out_netif) return ESP_ERR_INVALID_ARG;
    if (usb) return ESP_ERR_INVALID_STATE;
    esp_netif_inherent_config_t eth = ESP_NETIF_INHERENT_DEFAULT_ETH();
    // Static 192.168.88.1/24 on the board; lwIP dhcps offers 192.168.88.2 without router/DNS. The host forwards our IPv4 traffic.
    const esp_netif_ip_info_t ip = {
        .ip.addr = inet_addr(USB_IP),
        .gw.addr = inet_addr(USB_GATEWAY),
        .netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0),
    };
    eth.ip_info = &ip;
    eth.flags = ESP_NETIF_FLAG_AUTOUP;
    eth.get_ip_event = 0;
    eth.lost_ip_event = 0;
    eth.if_key = "USB_NCM";
    eth.if_desc = TAG;
    eth.route_prio = 100;
    tinyusb_net_config_t net = {.on_recv_callback = receive};
    ESP_RETURN_ON_ERROR(esp_read_mac(eth.mac, ESP_MAC_ETH), TAG, "MAC");
    usb_address_pair(eth.mac, net.mac_addr);
    ESP_RETURN_ON_ERROR(esp_read_mac(tud_network_mac_address, ESP_MAC_ETH), TAG, "rndis mac");
    const esp_netif_driver_ifconfig_t driver = {
        .handle = &usb, .transmit = transmit, .driver_free_rx_buffer = release_rx,
    };
    const esp_netif_config_t cfg = {
        .base = &eth, .driver = &driver, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    usb = esp_netif_new(&cfg);
    if (!usb) return ESP_ERR_NO_MEM;
    esp_netif_action_start(usb, NULL, 0, NULL);
    esp_err_t dhcps_rc = esp_netif_tcpip_exec(start_usb_dhcps, usb);
    if (dhcps_rc != ESP_OK) {
        ESP_LOGW(TAG, "usb dhcps start failed: %s", esp_err_to_name(dhcps_rc));
    }
    ESP_RETURN_ON_ERROR(esp_netif_set_default_netif(usb), TAG, "default NCM");
    esp_netif_dns_info_t dns = {.ip = ESP_IP4ADDR_INIT(1, 1, 1, 1)};
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(usb, ESP_NETIF_DNS_MAIN, &dns), TAG, "DNS");
    dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(8, 8, 8, 8);
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(usb, ESP_NETIF_DNS_BACKUP, &dns), TAG, "DNS backup");
    tinyusb_config_t dev = TINYUSB_DEFAULT_CONFIG();
    // Separate USB NCM handling onto core 0 so relay TLS crypto on core 1 does not starve it.
    dev.task.xCoreID = 0;
#if CONFIG_TINYUSB_NET_MODE_ECM_RNDIS
    dev.descriptor.full_speed_config = usb_desc_fs_cfg;
    dev.descriptor.string = usb_desc_strings;
    dev.descriptor.string_count = USB_DESC_STR_COUNT;
#endif
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&dev), TAG, "USB");
    net.user_context = usb;
    ESP_RETURN_ON_ERROR(tinyusb_net_init(&net), TAG, "NCM");
    tinyusb_config_cdcacm_t cdc = {.callback_line_coding_changed = line_coding};
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&cdc), TAG, "CDC");
    ESP_RETURN_ON_ERROR(tinyusb_console_init(TINYUSB_CDC_ACM_0), TAG, "console");
    if (xTaskCreate(link_task, "usbncm", 4096, NULL, 4, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    *out_netif = usb;
    return ESP_OK;
}
