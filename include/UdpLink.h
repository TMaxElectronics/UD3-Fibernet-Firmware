/*
 * The UDP side of the link to the PC (UdpLink.c): data socket, discovery, connection statistics
 */
#ifndef UDPLINK_INC
#define UDPLINK_INC

#include <stdint.h>

//results of UDP_classifyFrame besides the payload length of a transport frame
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
} ConnStats_t;

//creates the tasks for the data socket, the discovery socket and the statistics. Needs the IP stack to be started
void UDP_startTasks(void);

void UDP_dataTask(void * params);
void UDP_discoverTask(void * params);
void UDP_statsTask(void * params);

//send data to the last host we got a datagram from (dropped if there is none yet, or no link)
void UDP_sendToLastClient(uint8_t * data, uint16_t dataLength);
//1 if the calling task can send to a client now: a host has sent us a MIN frame, the link is up, and the caller is
//not the IP task (which would have to wait for itself). For output nobody may be there for (terminal text)
unsigned UDP_clientReachable(void);
//counts a frame from the UD3 for the statistics (rx is "from the PC", tx is "to the PC")
void UDP_countTxFrame(uint16_t length);
const ConnStats_t * UDP_getStats(void);
//datagrams sent to the client since the start, and how many of them the IP stack refused (for "linkstat")
void UDP_getSendCounts(uint32_t * sent, uint32_t * failed);

//What happened to the datagrams since the start, and who the client is (for "linkstat"). After a failed connect this
//tells whether the PC's frames arrived here at all, and where the UD3's frames went
typedef struct{
    uint32_t rxNotMin;      //datagrams on the data port that are no MIN frame
    uint32_t rxDroppedRaw;  //transport frames dropped because the UART carried the UD3's bootloader protocol
    uint32_t findAnswers;   //discovery replies handed to the IP stack
    uint32_t clientChanges; //the first client, and every other address or port after it
    uint32_t txNoClient;    //frames for the PC dropped because no host has sent us a MIN frame yet
    uint32_t txNoLink;      //frames for the PC dropped because the ethernet link was down
    unsigned haveClient;
    uint32_t clientAddress; //as FreeRTOS_inet_ntoa takes it
    uint16_t clientPort;
} UdpDiag_t;
void UDP_getDiag(UdpDiag_t * dst);

//Is a datagram a MIN transport frame (returns its payload length), another MIN frame (MIN_NON_TRANSPORT_FRAME) or
//something else (MIN_FRAME_INVALID)? Only looks at the header: one datagram has to be exactly one frame
uint16_t UDP_classifyFrame(uint8_t * data, int32_t length);

#endif
