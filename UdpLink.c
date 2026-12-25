/*
 * The UDP side of the link to the PC: the data socket (MIN frames, forwarded to and from the UD3), the discovery
 * reply and the connection statistics that iotop shows.
 */
#include <xc.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "UdpLink.h"
#include "FiberComms.h"
#include "min.h"
#include "LAN9250.h"
#include "SerialLink.h"
#include "UD3.h"
#include "LED.h"

static char FIND_queryString[] = "FINDReq=1;";
//the host we got the last datagram from: frames from the UD3 go there
static struct freertos_sockaddr lastClient;
static uint32_t clientLength = sizeof(lastClient);
static volatile unsigned haveClient = pdFALSE;     //set once a host has sent us anything, until then lastClient is invalid
static Socket_t dataSocket = NULL;
static ConnStats ConnectionStats;

//shortest MIN frame we can get: 3 header bytes, id, length, 4 byte crc, EOF
#define MIN_FRAME_MIN_LENGTH 10
//offset of the length byte in a transport frame (3 header bytes, id, 4 byte sequence number)
#define MIN_TRANSPORT_LENGTH_OFFSET 8

void UDP_startTasks(void){
    xTaskCreate(COMMS_udpDataHandler, APP_TASK_UDP_DATA_NAME, APP_TASK_UDP_DATA_STACK, NULL, APP_TASK_UDP_DATA_PRIO, NULL);
    xTaskCreate(COMMS_udpDiscoverHandler, APP_TASK_UDP_DISCOVER_NAME, APP_TASK_UDP_DISCOVER_STACK, NULL, APP_TASK_UDP_DISCOVER_PRIO, NULL);
    xTaskCreate(COMMS_statsHandler, APP_TASK_STATS_NAME, APP_TASK_STATS_STACK, NULL, APP_TASK_STATS_PRIO, NULL);
}

const ConnStats * UDP_getStats(void){
    return &ConnectionStats;
}

//a frame from the UD3 is about to be sent to the PC
void UDP_countTxFrame(uint16_t length){
    ConnectionStats.txPacketsTotal++;
    ConnectionStats.txBytesLast += length;
}

void COMMS_statsHandler(void * params){
    
    while(1){
        ConnectionStats.rxDataRateLast = ConnectionStats.rxBytesLast * 2;
        ConnectionStats.rxBytesLast = 0;
        ConnectionStats.rxDataRateAVG = ((ConnectionStats.rxDataRateAVG * 97) + (ConnectionStats.rxDataRateLast * 3)) / 100;
        
        ConnectionStats.txDataRateLast = ConnectionStats.txBytesLast * 2;
        ConnectionStats.txBytesLast = 0;
        ConnectionStats.txDataRateAVG = ((ConnectionStats.txDataRateAVG * 97) + (ConnectionStats.txDataRateLast * 3)) / 100;
        
        ConnectionStats.rxPacketRateLast = (ConnectionStats.rxPacketsTotal - ConnectionStats.rxPacketsLast) * 2;
        ConnectionStats.rxPacketsLast = ConnectionStats.rxPacketsTotal;
        ConnectionStats.rxPacketRateAVG = ((ConnectionStats.rxPacketRateAVG * 90) + (ConnectionStats.rxPacketRateLast * 10)) / 100;
        
        ConnectionStats.txPacketRateLast = (ConnectionStats.txPacketsTotal - ConnectionStats.txPacketsLast) * 2;
        ConnectionStats.txPacketsLast = ConnectionStats.txPacketsTotal;
        ConnectionStats.txPacketRateAVG = ((ConnectionStats.txPacketRateAVG * 90) + (ConnectionStats.txPacketRateLast * 10)) / 100;
        
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void COMMS_udpDataHandler(void * params){
    int32_t receivedDataLength;
    uint8_t * udpData = pvPortMalloc(COMMS_UDP_BUFFER_SIZE);
    struct freertos_sockaddr dataPort;

    //set up the socket for the data
	dataSocket = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_DGRAM, FREERTOS_IPPROTO_UDP);
    
	configASSERT( dataSocket != FREERTOS_INVALID_SOCKET );

	dataPort.sin_port = FreeRTOS_htons(COMMS_DATA_PORT);
	FreeRTOS_bind( dataSocket, &dataPort, sizeof( dataPort ) );

	while(1){
        //get a new buffer if the last one was handed to the UART
        if(udpData == NULL){
            udpData = pvPortMalloc(COMMS_UDP_BUFFER_SIZE);
            if(udpData == NULL){
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
        }

		receivedDataLength = FreeRTOS_recvfrom(dataSocket, udpData, COMMS_UDP_BUFFER_SIZE, 0, &lastClient, &clientLength);

        //check if we have received data or are here because of a timeout
        if(receivedDataLength > 0){
            haveClient = pdTRUE;

            //do a quick check on the received data. If it is a valid min frame and has the transport bit set we can immediately forward it without checking anything
            uint16_t length = min_checkUDPFrame(udpData, receivedDataLength);
            ConnectionStats.rxPacketsTotal++;
            ConnectionStats.rxBytesLast += receivedDataLength;

            if(!SERIAL_isRawMode()){
                if(length <= MAX_PAYLOAD){
                    //the UART frees the buffer once it is sent
                    SERIAL_queBuffer(udpData, receivedDataLength, 1);
                    LED_ethPacketReceivedHook();
                    udpData = NULL;
                }else if(length == MIN_NON_TRANSPORT_FRAME){
                    //if it is a non transport min frame we have to deal with it properly
                    min_poll(COMMS_UDP, udpData, receivedDataLength);
                }else{
                    //we have received an invalid min frame
                    SERIAL_printDebug("Invalid MIN frame received\r\n");
                }
            }
        }
	}
}

void COMMS_udpDiscoverHandler(void * params){
    int32_t receivedDataLength;
    uint8_t * udpData = pvPortMalloc(COMMS_UDP_BUFFER_SIZE);
    struct freertos_sockaddr dataPort;
    Socket_t discoverySocet;
    struct freertos_sockaddr discoverClient;
    uint32_t dClientLength = sizeof(discoverClient);

    //set up the socket for the data
	discoverySocet = FreeRTOS_socket( FREERTOS_AF_INET, FREERTOS_SOCK_DGRAM, FREERTOS_IPPROTO_UDP );
    
	configASSERT( discoverySocet != FREERTOS_INVALID_SOCKET );

	dataPort.sin_port = FreeRTOS_htons(COMMS_DISCOVER_PORT);
	FreeRTOS_bind( discoverySocet, &dataPort, sizeof( dataPort ) );

	while(1){
		receivedDataLength = FreeRTOS_recvfrom(discoverySocet, udpData, COMMS_UDP_BUFFER_SIZE, 0, &discoverClient, &dClientLength);
        
        //check if we have received data or are here because of a timeout
        if(receivedDataLength == sizeof(FIND_queryString)){
            if(memcmp(udpData, FIND_queryString, sizeof(FIND_queryString)) == 0){
                ConnectionStats.findPacketsTotal ++;

                //on the heap: this task has very little stack
                char * response = pvPortMalloc(FIND_MAX_RESPONSE_SIZE);
                char * IPAdrr = pvPortMalloc(16);
                if(response != NULL && IPAdrr != NULL){
                    const uint8_t * MACAdrr = FreeRTOS_GetMACAddress();
                    uint32_t ulIPAddress, ulNetMask, ulGatewayAddress, ulDNSServerAddress;
                    FreeRTOS_GetAddressConfiguration(&ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress);
                    FreeRTOS_inet_ntoa(ulIPAddress, IPAdrr);
                    int length = snprintf(response, FIND_MAX_RESPONSE_SIZE, "FIND=1;IP=%s;HWADDR=%02x:%02x:%02x:%02x:%02x:%02x;DeviceName=%s;SN=%s;deviceType=UD3;", IPAdrr, MACAdrr[0], MACAdrr[1], MACAdrr[2], MACAdrr[3], MACAdrr[4], MACAdrr[5], UD3_getName(), UD3_getSerial());
                    if(length >= FIND_MAX_RESPONSE_SIZE) length = FIND_MAX_RESPONSE_SIZE - 1;

                    //answer from the data socket, so the host sees the port it has to talk to
                    if(length > 0 && dataSocket != NULL) FreeRTOS_sendto(dataSocket, response, length, 0, &discoverClient, dClientLength);
                }
                vPortFree(response);
                vPortFree(IPAdrr);
            }
        }
	}
}

//send data to the last client we got a packet from
void UDP_sendToLastClient(uint8_t * data, uint16_t dataLength){
    //nobody to send it to yet
    if(!haveClient || dataSocket == NULL) return;
    if(!ETH_CheckLinkUp()) return;
    FreeRTOS_sendto(dataSocket, data, dataLength, 0, &lastClient, clientLength);
}

//quickly check if a received UDP packet is a min transport frame, a normal min frame or something entirely different (This does mean that min frames have to be aligned to a single UDP packet)
uint16_t min_checkUDPFrame(uint8_t * data, int32_t length){
    if(length < MIN_FRAME_MIN_LENGTH) return MIN_FRAME_INVALID;
    if(data[0] != 0xaa || data[1] != 0xaa || data[2] != 0xaa) return MIN_FRAME_INVALID;
    if(data[3] & 0x80U){
        //a transport frame has the 4 byte sequence number before the length
        if(length <= MIN_TRANSPORT_LENGTH_OFFSET) return MIN_FRAME_INVALID;
        return data[MIN_TRANSPORT_LENGTH_OFFSET]; //return length if the frame needs to be forwarded
    }
    return MIN_NON_TRANSPORT_FRAME;
}
