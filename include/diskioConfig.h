/*
 * Board specific part of the SD card driver (Modules/Pic32FastSd/mmcpic32.c): the chip select pin and the SPI
 * clock rates.
 */
#ifndef DISKIO_CONFIG_H
#define DISKIO_CONFIG_H

#include <xc.h>
#include "SPI.h"

//the SPI handle the driver was given with disk_setSPIHandle
extern SPIHandle_t * SD_spiHandle;

//chip select of the card: RB4, active low
#define CS_LOW()    LATBCLR = _LATB_LATB4_MASK
#define CS_HIGH()   LATBSET = _LATB_LATB4_MASK

//clock while the card is initialised (100 kHz to 400 kHz) and afterwards
#define FCLK_SLOW() SPI_setCLKFreq(SD_spiHandle, 400000)
#define FCLK_FAST() SPI_setCLKFreq(SD_spiHandle, 24000000)

#endif
