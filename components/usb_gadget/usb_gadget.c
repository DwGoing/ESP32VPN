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
#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdio.h>

#ifndef CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
#error "Enable CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF to isolate STA DHCP DNS"
#endif

static const char *TAG = "usbncm";
static esp_netif_t *usb;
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
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t usb_gadget_start(esp_netif_t **out_netif)
{
    if (!out_netif) return ESP_ERR_INVALID_ARG;
    if (usb) return ESP_ERR_INVALID_STATE;
    esp_netif_inherent_config_t eth = ESP_NETIF_INHERENT_DEFAULT_ETH();
    // Neither side of the NCM link uses DHCP. The host forwards our IPv4 traffic.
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
    ESP_RETURN_ON_ERROR(esp_netif_set_default_netif(usb), TAG, "default NCM");
    esp_netif_dns_info_t dns = {.ip = ESP_IP4ADDR_INIT(1, 1, 1, 1)};
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(usb, ESP_NETIF_DNS_MAIN, &dns), TAG, "DNS");
    dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(8, 8, 8, 8);
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(usb, ESP_NETIF_DNS_BACKUP, &dns), TAG, "DNS backup");
    tinyusb_config_t dev = TINYUSB_DEFAULT_CONFIG();
    // Separate USB NCM handling onto core 0 so relay TLS crypto on core 1 does not starve it.
    dev.task.xCoreID = 0;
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
