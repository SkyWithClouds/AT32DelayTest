#pragma once
#include "at32f402_405.h"
#include "at32f402_405_usb.h"
#include <stdio.h>
#define USE_OTG_DEVICE_MODE
#define USE_OTG_HOST_MODE
#define USB_OTG_HS
#define USB_VBUS_IGNORE
#define USBH_DEBUG(...)
#define USBD_RX_SIZE 128
#define USBD_EP0_TX_SIZE 24
#define USBD_EP1_TX_SIZE 20
#define USBD_EP2_TX_SIZE 20
#define USBD_EP3_TX_SIZE 20
#define USBD_EP4_TX_SIZE 20
#define USBD_EP5_TX_SIZE 20
#define USBD_EP6_TX_SIZE 20
#define USBD_EP7_TX_SIZE 20
#define USBD2_RX_SIZE 256
#define USBD2_EP0_TX_SIZE 64
#define USBD2_EP1_TX_SIZE 64
#define USBD2_EP2_TX_SIZE 64
#define USBD2_EP3_TX_SIZE 64
#define USBD2_EP4_TX_SIZE 64
#define USBD2_EP5_TX_SIZE 64
#define USBD2_EP6_TX_SIZE 64
#define USBD2_EP7_TX_SIZE 64
#define USBH_RX_FIFO_SIZE 128
#define USBH_NP_TX_FIFO_SIZE 96
#define USBH_P_TX_FIFO_SIZE 96
#define USBH2_RX_FIFO_SIZE 512
#define USBH2_NP_TX_FIFO_SIZE 256
#define USBH2_P_TX_FIFO_SIZE 256
void usb_delay_ms(uint32_t ms);
void usb_delay_us(uint32_t us);
