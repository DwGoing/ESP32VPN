#pragma once
#include "esp_netif.h"
#include <stdbool.h>
#include <stddef.h>
#include <net/if.h>

#define USB_IP "192.168.88.1"
#define USB_GATEWAY "192.168.88.2"

esp_err_t usb_gadget_start(esp_netif_t **out_netif);
bool usb_gadget_link(void);
bool usb_gadget_host_leased(void);
bool usb_gadget_ip(char *out, size_t size);

// Fail closed for host-bound traffic when the host is absent.
bool usb_gadget_uplink(struct ifreq *iface);
