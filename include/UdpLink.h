/*
 * The UDP side of the link to the PC (UdpLink.c): data socket, discovery, connection statistics
 */
#ifndef UDPLINK_INC
#define UDPLINK_INC

#include <stdint.h>

//results of min_checkUDPFrame besides the payload length of a transport frame
#define MIN_FRAME_INVALID 0xffff
#define MIN_NON_TRANSPORT_FRAME 0xfffe

typedef struct{
    uint32_t findPacketsTotal;
    
    uint32_t rxPacketsTotal;
    uint32_t rxPacketsLast;
    uint32_t rxBytesLast;
    uint32_t rxDataRateLast;
    uint32_t rxDataRateAVG;
    uint32_t rxPacketRateLast;
    uint32_t rxPacketRateAVG;
    
    uint32_t txPacketsTotal;
    uint32_t txPacketsLast;
    uint32_t txBytesLast;
    uint32_t txDataRateLast;
    uint32_t txDataRateAVG;
    uint32_t txPacketRateLast;
    uint32_t txPacketRateAVG;
} ConnStats;

//creates the tasks for the data socket, the discovery socket and the statistics. Needs the IP stack to be started
void UDP_startTasks(void);

void COMMS_udpDataHandler(void * params);
void COMMS_udpDiscoverHandler(void * params);
void COMMS_statsHandler(void * params);

//send data to the last host we got a datagram from (dropped if there is none yet, or no link)
void UDP_sendToLastClient(uint8_t * data, uint16_t dataLength);
//counts a frame from the UD3 for the statistics (rx is "from the PC", tx is "to the PC")
void UDP_countTxFrame(uint16_t length);
const ConnStats * UDP_getStats(void);

//Is a datagram a MIN transport frame (returns its payload length), another MIN frame (MIN_NON_TRANSPORT_FRAME) or
//something else (MIN_FRAME_INVALID)? Only looks at the header: one datagram has to be exactly one frame
uint16_t min_checkUDPFrame(uint8_t * data, int32_t length);

#endif
