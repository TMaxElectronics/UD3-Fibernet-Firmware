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

//What happened to the frames since the start, for "linkstat": tells whether a frame of the PC got as far as the chip
typedef struct{
    uint32_t rxFrames;      //read from the chip and handed to the IP stack
    uint32_t rxErrorFrames; //the chip marked them as damaged (CRC, length, ...): dropped
    uint32_t rxNoBuffer;    //no network buffer for them: dropped
    uint32_t rxNotForUs;    //not for our MAC address and no broadcast: dropped
    uint32_t rxQueueFull;   //the IP task's queue was full: dropped
    uint32_t txFrames;      //written to the chip
    uint32_t txFailed;      //not written: the chip was busy for too long or had no room
} EthStats_t;
const EthStats_t * ETH_getStats(void);

uint8_t CMD_getMacState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

#endif
