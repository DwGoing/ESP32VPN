#include "usb_gadget.h"
#include "usb_address.h"
#include "tusb_conf.h"
#include "usb_msos20.h"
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
static atomic_bool download;
static atomic_bool host_leased;

bool usb_gadget_link(void)
{
    return tud_mounted();
}

bool usb_gadget_host_leased(void)
{
    return atomic_load(&host_leased);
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
    esp_err_t err = tinyusb_net_send_sync(buffer, len, NULL, pdMS_TO_TICKS(100));
    // esp_tinyusb returns ESP_FAIL before accepting a frame when all NCM
    // buffers are busy. Give USB one tick to drain. Never replay a timeout.
    if (err == ESP_FAIL) {
        vTaskDelay(1);
        err = tinyusb_net_send_sync(buffer, len, NULL, pdMS_TO_TICKS(100));
    }
    return err;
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
                // Boot-time start may race netif bring-up; retry on the 2 s log cadence until dhcps sticks.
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
    atomic_store(&host_leased, true);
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

// Supply a custom device descriptor (bcdUSB 0x0201 + distinct PID 0x4021) alongside BOS
// and MS OS 2.0 callbacks so Windows 10 (1903+)/11 auto-bind inbox UsbNcm.sys (WINNCM)
// while macOS (AppleUSBNCM) and Linux (cdc_ncm) bind standard CDC-NCM natively.
// Config and string descriptors stay on esp_tinyusb's built-in CDC+NCM defaults.
static const tusb_desc_device_t usb_desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = USB_DESC_BCD_USB_BOS,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
#if CONFIG_TINYUSB_DESC_USE_ESPRESSIF_VID
    .idVendor           = TINYUSB_ESPRESSIF_VID,
#else
    .idVendor           = CONFIG_TINYUSB_DESC_CUSTOM_VID,
#endif
    .idProduct          = USB_DESC_PID_CDC_NCM,
    .bcdDevice          = CONFIG_TINYUSB_DESC_BCD_DEVICE,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

static const uint8_t usb_desc_bos[] = { USB_DESC_BOS_INIT };
static const uint8_t usb_desc_ms_os_20[] = { USB_DESC_MS_OS_20_INIT(USB_MS_OS_20_NCM_FIRST_ITF) };

_Static_assert(sizeof(usb_desc_bos) == USB_BOS_TOTAL_LEN, "BOS descriptor length mismatch");
_Static_assert(USB_BOS_TOTAL_LEN == TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN,
               "BOS descriptor must match TinyUSB MS OS 2.0 macro sizes");
_Static_assert(sizeof(usb_desc_ms_os_20) == USB_MS_OS_20_DESC_LEN, "MS OS 2.0 length mismatch");

uint8_t const *tud_descriptor_bos_cb(void)
{
    return usb_desc_bos;
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
        request->bmRequestType_bit.direction == TUSB_DIR_IN &&
        request->bRequest == USB_MS_OS_20_VENDOR_CODE &&
        request->wValue == 0 &&
        request->wIndex == USB_MS_OS_20_DESCRIPTOR_INDEX) {
        return tud_control_xfer(rhport, request, (void *)(uintptr_t)usb_desc_ms_os_20,
                                sizeof(usb_desc_ms_os_20));
    }
    return false;
}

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
    dev.descriptor.device = &usb_desc_device;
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
