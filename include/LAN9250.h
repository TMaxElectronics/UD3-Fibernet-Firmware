/*
 * LAN9250 ethernet controller (MAC and PHY) on SPI 2 (LAN9250.c)
 */
#ifndef LAN9250_INC
#define LAN9250_INC

#include <stdint.h>
#include "FreeRTOS.h"
#include "TTerm.h"

//Resets and configures the chip and creates the task that polls it. Called by the IP task
//(xNetworkInterfaceInitialise); doesn't return until the chip has answered
void ETH_init();

//sends one ethernet frame. pdFALSE if the chip couldn't be reached or has no room for it (the frame is dropped)
BaseType_t ETH_writePacket(uint8_t * data, uint16_t length);

unsigned ETH_CheckLinkUp();

uint8_t CMD_getMacState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

#endif
