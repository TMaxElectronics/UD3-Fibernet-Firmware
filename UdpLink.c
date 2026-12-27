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
#include "NetConfig.h"
#include "version_info.h"
#include "LED.h"

#if COMMS_UDP_BUFFER_SIZE < MIN_FORWARD_BUFFER_SIZE
#error "COMMS_UDP_BUFFER_SIZE is smaller than the longest MIN frame"
#endif

static char FIND_queryString[] = "FINDReq=1;";
//the host we got the last MIN frame from: frames from the UD3 go there. Written by the data task and read by the
//tasks that send to the PC, so both copy it in a critical section
static struct freertos_sockaddr lastClient;
static const uint32_t clientLength = sizeof(lastClient);
static volatile unsigned haveClient = pdFALSE;     //set once a host has sent us anything, until then lastClient is invalid
static Socket_t dataSocket = NULL;
static ConnStats_t ConnectionStats;
//datagrams handed to the IP stack for the client, and how many of them it didn't take (no buffer, no room in its queue)
static uint32_t UDP_sentDatagrams = 0;
static uint32_t UDP_failedDatagrams = 0;
//what happened to the datagrams besides that (UdpDiag_t), for "linkstat"
static UdpDiag_t UDP_diag;

//shortest MIN frame we can get: 3 header bytes, id, length, 4 byte crc, EOF
#define MIN_FRAME_MIN_LENGTH 10
//offset of the length byte in a transport frame (3 header bytes, id, 4 byte sequence number)
#define MIN_TRANSPORT_LENGTH_OFFSET 8

void UDP_startTasks(void){
    xTaskCreate(UDP_dataTask, APP_TASK_UDP_DATA_NAME, APP_TASK_UDP_DATA_STACK, NULL, APP_TASK_UDP_DATA_PRIO, NULL);
    xTaskCreate(UDP_discoverTask, APP_TASK_UDP_DISCOVER_NAME, APP_TASK_UDP_DISCOVER_STACK, NULL, APP_TASK_UDP_DISCOVER_PRIO, NULL);
    xTaskCreate(UDP_statsTask, APP_TASK_STATS_NAME, APP_TASK_STATS_STACK, NULL, APP_TASK_STATS_PRIO, NULL);
}

const ConnStats_t * UDP_getStats(void){
    return &ConnectionStats;
}

//a frame from the UD3 is about to be sent to the PC
void UDP_countTxFrame(uint16_t length){
    ConnectionStats.txPacketsTotal++;
    ConnectionStats.txBytesLast += length;
}

//The statistics task runs twice a second: what was counted since the last round, times 2, is the rate per second.
//The averages are running averages, with 3 % (data) and 10 % (packets) of the new value per round.

//The averages are kept times 100 (sums[]), so the fractions aren't lost in every round: with whole numbers a steady
//8 packets/s showed an average of 0. Good for rates up to 4 million per second.
#define STATS_DATA_WEIGHT   3
#define STATS_PACKET_WEIGHT 10

//one round of a running average: *sum is the average times 100, weight is the new value's share in percent
static uint32_t UDP_updateAverage(uint32_t * sum, uint32_t value, uint32_t weight){
    *sum = *sum - (*sum * weight) / 100 + value * weight;
    return (*sum + 50) / 100;
}

//bytes counted since the last round (reset here) -> data rate and its average
static void UDP_updateDataRate(uint32_t * bytes, uint32_t * rateLast, uint32_t * rateAVG, uint32_t * sum){
    *rateLast = *bytes * 2;
    *bytes = 0;
    *rateAVG = UDP_updateAverage(sum, *rateLast, STATS_DATA_WEIGHT);
}

//packets counted in total -> packet rate and its average
static void UDP_updatePacketRate(uint32_t packetsTotal, uint32_t * packetsLast, uint32_t * rateLast, uint32_t * rateAVG, uint32_t * sum){
    *rateLast = (packetsTotal - *packetsLast) * 2;
    *packetsLast = packetsTotal;
    *rateAVG = UDP_updateAverage(sum, *rateLast, STATS_PACKET_WEIGHT);
}

void UDP_statsTask(void * params){
    ConnStats_t * s = &ConnectionStats;
    //the four averages times 100
    static uint32_t sums[4];
    
    while(1){
        UDP_updateDataRate(&s->rxBytesLast, &s->rxDataRateLast, &s->rxDataRateAVG, &sums[0]);
        UDP_updateDataRate(&s->txBytesLast, &s->txDataRateLast, &s->txDataRateAVG, &sums[1]);
        
        UDP_updatePacketRate(s->rxPacketsTotal, &s->rxPacketsLast, &s->rxPacketRateLast, &s->rxPacketRateAVG, &sums[2]);
        UDP_updatePacketRate(s->txPacketsTotal, &s->txPacketsLast, &s->txPacketRateLast, &s->txPacketRateAVG, &sums[3]);
        
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void UDP_dataTask(void * params){
    int32_t receivedDataLength;
    uint8_t * udpData = pvPortMalloc(COMMS_UDP_BUFFER_SIZE);
    struct freertos_sockaddr dataPort;
    struct freertos_sockaddr sender;
    uint32_t senderLength = sizeof(sender);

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

		receivedDataLength = FreeRTOS_recvfrom(dataSocket, udpData, COMMS_UDP_BUFFER_SIZE, 0, &sender, &senderLength);

        //check if we have received data or are here because of a timeout
        if(receivedDataLength > 0){
            //do a quick check on the received data. If it is a valid min frame and has the transport bit set we can immediately forward it without checking anything
            uint16_t length = UDP_classifyFrame(udpData, receivedDataLength);

            //whoever sends us MIN frames gets the UD3's frames from now on (anything else doesn't change that)
            if(length != MIN_FRAME_INVALID){
                taskENTER_CRITICAL();
                if(!haveClient || lastClient.sin_addr != sender.sin_addr || lastClient.sin_port != sender.sin_port) UDP_diag.clientChanges++;
                lastClient = sender;
                haveClient = pdTRUE;
                taskEXIT_CRITICAL();
            }else{
                UDP_diag.rxNotMin++;
            }
            ConnectionStats.rxPacketsTotal++;
            ConnectionStats.rxBytesLast += receivedDataLength;

            if(length == MIN_NON_TRANSPORT_FRAME){
                //A non transport min frame has to be dealt with properly: keys for our terminal, or a frame that
                //is sent on to the UD3. Also while the UD3 is flashed (the terminal stays usable from the PC then;
                //what is meant for the UD3 is dropped in min_tx_finished)
                min_poll(COMMS_UDP, udpData, receivedDataLength);
            }else if(!SERIAL_isRawMode()){
                if(length <= MAX_PAYLOAD){
                    //the UART frees the buffer once it is sent
                    SERIAL_queBuffer(udpData, receivedDataLength, 1);
                    LED_ethPacketReceivedHook();
                    udpData = NULL;
                }else{
                    //we have received an invalid min frame
                    SERIAL_printDebug("Invalid MIN frame received\r\n");
                }
            }else{
                //the UART carries the bootloader protocol of the UD3: the frame is dropped
                UDP_diag.rxDroppedRaw++;
            }
        }
	}
}

void UDP_discoverTask(void * params){
    int32_t receivedDataLength;
    uint8_t * udpData = pvPortMalloc(FIND_QUERY_BUFFER_SIZE);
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
		receivedDataLength = FreeRTOS_recvfrom(discoverySocet, udpData, FIND_QUERY_BUFFER_SIZE, 0, &discoverClient, &dClientLength);
        
        //check if we have received data or are here because of a timeout
        if(receivedDataLength == sizeof(FIND_queryString)){
            if(memcmp(udpData, FIND_queryString, sizeof(FIND_queryString)) == 0){
                ConnectionStats.findPacketsTotal ++;

                //on the heap: this task has very little stack
                char * response = pvPortMalloc(FIND_MAX_RESPONSE_SIZE);
                char * IPAdrr = pvPortMalloc(NETCFG_IP_TEXT_SIZE);
                if(response != NULL && IPAdrr != NULL){
                    const uint8_t * MACAdrr = FreeRTOS_GetMACAddress();
                    //the fields this firmware has always sent, then the terminal and the UD3's state, then the
                    //firmware's version (version_info.h). Hosts skip the fields they don't know
                    NETCFG_getIpText(IPAdrr);
                    int length = snprintf(response, FIND_MAX_RESPONSE_SIZE, "FIND=1;IP=%s;HWADDR=%02x:%02x:%02x:%02x:%02x:%02x;DeviceName=%s;SN=%s;deviceType=UD3;FiberTerm=1;UD3State=%s;" FIBERNET_VERSION_FIND_FIELDS, IPAdrr, MACAdrr[0], MACAdrr[1], MACAdrr[2], MACAdrr[3], MACAdrr[4], MACAdrr[5], UD3_getName(), UD3_getSerial(), UD3_getStateName());
                    if(length >= FIND_MAX_RESPONSE_SIZE) length = FIND_MAX_RESPONSE_SIZE - 1;

                    //answer from the data socket, so the host sees the port it has to talk to
                    if(length > 0 && dataSocket != NULL && FreeRTOS_sendto(dataSocket, response, length, 0, &discoverClient, dClientLength) > 0) UDP_diag.findAnswers++;
                }
                vPortFree(response);
                vPortFree(IPAdrr);
            }
        }
	}
}

//(FreeRTOS_IP_Private.h)
extern BaseType_t xIsCallingFromIPTask(void);

unsigned UDP_clientReachable(void){
    if(!haveClient || dataSocket == NULL) return 0;
    if(!ETH_CheckLinkUp()) return 0;
    //Events are also raised from the IP task (address assigned). A send from there waits for the IP task itself
    //when the network buffers or its queue are full, and its stack is not sized for it
    if(xIsCallingFromIPTask() != pdFALSE) return 0;
    return 1;
}

//send data to the last client we got a packet from
void UDP_sendToLastClient(uint8_t * data, uint16_t dataLength){
    //nobody to send it to yet
    if(!haveClient || dataSocket == NULL){
        UDP_diag.txNoClient++;
        return;
    }
    if(!ETH_CheckLinkUp()){
        UDP_diag.txNoLink++;
        return;
    }

    //the data task may be writing a new client right now
    struct freertos_sockaddr client;
    taskENTER_CRITICAL();
    client = lastClient;
    taskEXIT_CRITICAL();
    UDP_sentDatagrams++;
    if(FreeRTOS_sendto(dataSocket, data, dataLength, 0, &client, clientLength) <= 0) UDP_failedDatagrams++;
}

void UDP_getDiag(UdpDiag_t * dst){
    taskENTER_CRITICAL();
    *dst = UDP_diag;
    dst->haveClient = haveClient;
    dst->clientAddress = lastClient.sin_addr;
    dst->clientPort = FreeRTOS_ntohs(lastClient.sin_port);
    taskEXIT_CRITICAL();
}

void UDP_getSendCounts(uint32_t * sent, uint32_t * failed){
    *sent = UDP_sentDatagrams;
    *failed = UDP_failedDatagrams;
}

//quickly check if a received UDP packet is a min transport frame, a normal min frame or something entirely different (This does mean that min frames have to be aligned to a single UDP packet)
uint16_t UDP_classifyFrame(uint8_t * data, int32_t length){
    if(length < MIN_FRAME_MIN_LENGTH) return MIN_FRAME_INVALID;
    if(data[0] != 0xaa || data[1] != 0xaa || data[2] != 0xaa) return MIN_FRAME_INVALID;
    if(data[3] & 0x80U){
        //a transport frame has the 4 byte sequence number before the length
        if(length <= MIN_TRANSPORT_LENGTH_OFFSET) return MIN_FRAME_INVALID;
        return data[MIN_TRANSPORT_LENGTH_OFFSET]; //return length if the frame needs to be forwarded
    }
    return MIN_NON_TRANSPORT_FRAME;
}
