#pragma once
#define HEXT_VALUE 12000000U
#define HICK_VALUE 8000000U
#define LEXT_VALUE 32768U
#define HEXT_STARTUP_TIMEOUT 0x3000U
#define CRM_MODULE_ENABLED
#include "at32f402_405_crm.h"
#define FLASH_MODULE_ENABLED
#include "at32f402_405_flash.h"
#define PWC_MODULE_ENABLED
#include "at32f402_405_pwc.h"
#define MISC_MODULE_ENABLED
#include "at32f402_405_misc.h"
#define GPIO_MODULE_ENABLED
#include "at32f402_405_gpio.h"
#define SCFG_MODULE_ENABLED
#include "at32f402_405_scfg.h"
#define EXINT_MODULE_ENABLED
#include "at32f402_405_exint.h"
#define DMA_MODULE_ENABLED
#include "at32f402_405_dma.h"
#define TMR_MODULE_ENABLED
#include "at32f402_405_tmr.h"
#define SPI_MODULE_ENABLED
#include "at32f402_405_spi.h"
#define USB_MODULE_ENABLED
#include "at32f402_405_usb.h"
