/*
 * File:   FiberCommys.c
 * Author: Thorb
 *
 * Created on October 20, 2020, 6:07 PM
 */


#include <xc.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "FiberComms.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_DHCP.h"
#include "min.h"
#include "LAN9250.h"
#include "SerialLink.h"
#include "min_id.h"
#include "TTerm.h"
#include "startup.h"
#include "Boot.h"
#include "TTerm_cwd.h"
#include "stream_buffer.h"
#include "semphr.h"
#include "task.h"
#include "apps/iotop.h"
#include "LED.h"

char FIND_queryString[] = "FINDReq=1;";
struct min_context * COMMS_UDP;
struct min_context * COMMS_UART;
struct freertos_sockaddr lastClient;
static uint32_t clientLength = sizeof(lastClient);
static volatile unsigned haveClient = pdFALSE;     //set once a host has sent us anything, until then lastClient is invalid
static Socket_t dataSocket = NULL;
static TERMINAL_HANDLE * term;
//the same, for libraries (TTerm_config.h)
TERMINAL_HANDLE * TERM_handle = NULL;
static uint8_t dhcpEnable = pdTRUE;
ConnStats ConnectionStats;

StreamBufferHandle_t streamRx;

//one mutex per MIN context, see min_tx_lock()
static SemaphoreHandle_t udpTxMutex;
static SemaphoreHandle_t uartTxMutex;

#define STREAM_SIZE 255

//shortest MIN frame we can get: 3 header bytes, id, length, 4 byte crc, EOF
#define MIN_FRAME_MIN_LENGTH 10
//offset of the length byte in a transport frame (3 header bytes, id, 4 byte sequence number)
#define MIN_TRANSPORT_LENGTH_OFFSET 8

void Term_task(void *pvParameters);



void COMMS_init(){
    //create the tx locks before anything can send a frame
    udpTxMutex = xSemaphoreCreateMutex();
    uartTxMutex = xSemaphoreCreateMutex();
    configASSERT(udpTxMutex != NULL && uartTxMutex != NULL);

    //initialize min contexts
    COMMS_UDP = pvPortMalloc(sizeof(struct min_context));
    COMMS_UART = pvPortMalloc(sizeof(struct min_context));
    memset(COMMS_UDP, 0, sizeof(struct min_context));
    memset(COMMS_UART, 0, sizeof(struct min_context));
    min_init_context(COMMS_UDP, COMMS_UDP);
    min_init_context(COMMS_UART, COMMS_UART);
    
    TERM_addCommand(CMD_ifconfig, "ifconfig", "displays network interface parameters", 0, &TERM_defaultList);
    TERM_addCommand(CMD_testAlarm, "testAlarm", "sends an alarm to the UD3", 0, &TERM_defaultList);
    TERM_addCommand(CMD_boot, "boot", "Bootloader", 0, &TERM_defaultList);
    TERM_addCommand(CMD_echo, "echo", "echo echo", 0, &TERM_defaultList);
    
    iotop_stat_ptr(&ConnectionStats);
    
    streamRx = xStreamBufferCreate(STREAM_SIZE,1);
    term = TERM_createNewHandle(SERIAL_termPrint, 0, 1, &TERM_defaultList, 0, "root");
    TERM_handle = term;
    
    xTaskCreate(Term_task, "Term", configMINIMAL_STACK_SIZE + 500, term, tskIDLE_PRIORITY + 2, NULL);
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
                    int length = snprintf(response, FIND_MAX_RESPONSE_SIZE, "FIND=1;IP=%s;HWADDR=%02x:%02x:%02x:%02x:%02x:%02x;DeviceName=%s;SN=%s;deviceType=UD3;", IPAdrr, MACAdrr[0], MACAdrr[1], MACAdrr[2], MACAdrr[3], MACAdrr[4], MACAdrr[5], UD3_name, UD3_sn);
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
void COMMS_sendDataToLastClient(uint8_t * data, uint16_t dataLength){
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

static void send_and_free(uint8_t * min_payload, uint16_t len_payload){
    ConnectionStats.txPacketsTotal++;
    ConnectionStats.txBytesLast += len_payload;
    //we got a valid transport frame from the UD3, so we send it on to the PC
    COMMS_sendDataToLastClient(min_payload, len_payload);
    LED_minPacketReceivedHook();
    vPortFree(min_payload); //the data is copied by the send function so we can free it here
}

//handle incoming MIN frames (except for transport frames from UDP as those are forwarded immediately)
void min_application_handler(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port){
    if(!deviceReady) if(startupMINHandler(min_id, min_payload, len_payload, port)) return;
    
    if(min_id == 0xff){ //frame needs to be forwarded
        if(port == COMMS_UDP){
            //we should never actually get here
            SERIAL_queBuffer(min_payload, len_payload, 1);
            LED_ethPacketReceivedHook();
        }else if(port == COMMS_UART){
            //we got a valid transport frame from the UD3, so we send it on to the PC
            send_and_free(min_payload, len_payload);
        }
    }else{
        
        switch(min_id){
            case MIN_ID_DEBUG:
                xStreamBufferSend(streamRx, min_payload, len_payload,2);
                break;
            default:
                if(port == COMMS_UDP){
                    min_send_frame(COMMS_UART, min_id, min_payload, len_payload);
                }else if(port == COMMS_UART){
                    min_send_frame(COMMS_UDP, min_id, min_payload, len_payload);
                }
        }
    }
}

void Term_task(void *pvParameters){
    TERMINAL_HANDLE * termPtr = pvParameters;
    uint8_t c;
    while(1){
        xStreamBufferReceive(streamRx, &c,sizeof(c), portMAX_DELAY);
        TERM_processBuffer(&c, sizeof(c), termPtr);
    }
}

//Commands run inline in Term_task (TERM_startTaskPerCommand is off), so while one runs nothing else reads
//streamRx: an interactive command (top, iotop, tte) reads its keys here. Escape sequences are decoded into
//TTerm's key codes (_VT100_CURSOR_UP etc.), as TTerm does for its own input. Returns 0 after the timeout.
//Other terminals (the FTP server) have no key input: they get CTRL_C at once, so a live view draws once and ends.
static int16_t FIBER_termGetByte(TickType_t timeout){
    uint8_t c;
    return xStreamBufferReceive(streamRx, &c, 1, timeout) == 1 ? c : -1;
}

uint16_t FIBER_termGetKey(TERMINAL_HANDLE * handle, TickType_t timeout){
    if(handle != TERM_handle) return CTRL_C;
    int16_t c = FIBER_termGetByte(timeout);
    if(c < 0) return 0;
    if(c != 0x1b) return c;

    //the rest of a sequence follows right away; a lone ESC is returned as such
    c = FIBER_termGetByte(pdMS_TO_TICKS(20));
    if(c < 0) return 0x1b;
    if(c == 'O'){
        c = FIBER_termGetByte(pdMS_TO_TICKS(20));
        if(c == 'H') return _VT100_KEY_POS1;
        if(c == 'F') return _VT100_KEY_END;
        return _VT100_INVALID;
    }
    if(c != '[') return _VT100_INVALID;

    uint8_t num = 0;
    uint8_t len = 0;
    while(len++ < 8){
        c = FIBER_termGetByte(pdMS_TO_TICKS(20));
        if(c < 0) return _VT100_INVALID;
        if(c >= '0' && c <= '9'){
            if(num == 0) num = c;
            continue;
        }
        if(c == ';') continue;
        switch(c){
            case 'A': return _VT100_CURSOR_UP;
            case 'B': return _VT100_CURSOR_DOWN;
            case 'C': return _VT100_CURSOR_FORWARD;
            case 'D': return _VT100_CURSOR_BACK;
            case 'H': return _VT100_KEY_POS1;
            case 'F': return _VT100_KEY_END;
            case 'Z': return _VT100_BACKWARDS_TAB;
            case '~':
                switch(num){
                    case '1': case '7': return _VT100_KEY_POS1;
                    case '2': return _VT100_KEY_INS;
                    case '3': return _VT100_KEY_DEL;
                    case '4': case '8': return _VT100_KEY_END;
                    case '5': return _VT100_KEY_PAGE_UP;
                    case '6': return _VT100_KEY_PAGE_DOWN;
                }
                return _VT100_INVALID;
            default:
                return _VT100_INVALID;
        }
    }
    return _VT100_INVALID;
}

uint32_t min_time_ms(){
    return (xTaskGetTickCount() * portTICK_RATE_MS);
}

uint16_t min_tx_space(void * port){
    //frames are buffered on the heap, so the free heap is our tx space
    size_t freeHeap = xPortGetFreeHeapSize();
    return (freeHeap > 0xffff) ? 0xffff : (uint16_t) freeHeap;
}

static SemaphoreHandle_t COMMS_txMutexFor(void * port){
    return (port == COMMS_UART) ? uartTxMutex : udpTxMutex;
}

void min_tx_lock(void * port){
    //before the scheduler runs there is only one context, and blocking isn't possible
    if(xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return;
    xSemaphoreTake(COMMS_txMutexFor(port), portMAX_DELAY);
}

void min_tx_unlock(void * port){
    if(xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return;
    xSemaphoreGive(COMMS_txMutexFor(port));
}

void min_tx_byte(void * port, uint8_t byte){
    struct min_context * ctx = port;
    if(ctx->tx_data_buffer == NULL) return;
    if(ctx->tx_data_position<ctx->tx_data_buffer_size){
        ctx->tx_data_buffer[ctx->tx_data_position] = byte;
        ctx->tx_data_position++;
    }
}

void min_tx_start(void * port, uint16_t on_wire_len){
    struct min_context * ctx = port;
    if(ctx->tx_data_buffer) return;
    ctx->tx_data_position = 0;
    ctx->tx_data_buffer = pvPortMalloc(on_wire_len);
    ctx->tx_data_buffer_size = (ctx->tx_data_buffer != NULL) ? on_wire_len : 0;
}

void min_tx_finished(void * port){
    struct min_context * ctx = port;
    if(ctx->tx_data_buffer == NULL) return;
    if(port == COMMS_UART){
        SERIAL_queBuffer(ctx->tx_data_buffer, ctx->tx_data_position, 1);
    }else{
        COMMS_sendDataToLastClient(ctx->tx_data_buffer, ctx->tx_data_position);
        vPortFree(ctx->tx_data_buffer);
    }
    ctx->tx_data_position = 0;
    ctx->tx_data_buffer = 0;
}

static void COMMS_pushEvent(Event evt){
    min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) &evt, sizeof(Event));
}

void COMMS_eventHook(Event evt){
    char cBuffer[16];
    uint32_t ulIPAddress, ulNetMask, ulGatewayAddress, ulDNSServerAddress;
    
    COMMS_pushEvent(evt);
    char buffer[50];
    
    switch(evt){
        case ETH_INIT_FAIL:
            COMMS_pushAlarm(ALARM_PRIO_CRITICAL, "Fibernet initialization failed: LAN9250 could not be initialized, retrying", ALARM_NO_VALUE);
            TERM_printDebug(term, "LAN9250 initialization failed!\r\n");
            break;
            
        case ETH_INIT_DONE:
            COMMS_pushAlarm(ALARM_PRIO_INFO, "LAN9250 initialization complete", ALARM_NO_VALUE);
            TERM_printDebug(term, "LAN9250 initialized\r\n");
            break;
            
        case ETH_LINK_UP:
            TERM_printDebug(term, "link up\r\n");
            break;
            
        case ETH_LINK_DOWN:
            TERM_printDebug(term, "link down\r\n");
            break;
            
        case ETH_DHCP_SUCCESS:
            
            FreeRTOS_GetAddressConfiguration( &ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress );
            FreeRTOS_inet_ntoa( ulIPAddress, cBuffer );
            char * string;
            if(dhcpEnable){
                string = "DHCP";
            }else{
                string = "IP";
            }
            snprintf(buffer,sizeof(buffer),"%s Successful (IP=%s)",string, cBuffer);
            COMMS_pushAlarm(ALARM_PRIO_INFO, buffer, ALARM_NO_VALUE);
            TERM_printDebug(term, "%s Successful (IP=%s)\r\n",string, cBuffer);
            break;
            
        case ETH_DHCP_FAIL:
            FreeRTOS_GetAddressConfiguration( &ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress );
            FreeRTOS_inet_ntoa( ulIPAddress, cBuffer );
            TERM_printDebug(term, "DHCP Failed - reverted to defaults (IP=%s)\r\n", cBuffer);
            break;
            
        case FS_CARD_CONNECTED:
            TERM_printDebug(term, "SD card connected\r\n");
            break;
            
        case FS_CARD_REMOVED:
            TERM_printDebug(term, "SD card removed\r\n");
            break;
            
        case FTP_CLIENT_CONNECTED:
            TERM_printDebug(term, "FTP client connected\r\n");
            break;
            
        case FTP_CLIENT_DISCONNECTED:
            TERM_printDebug(term, "FTP client disconnected\r\n");
            break;
            
        default:
            SERIAL_print("unknown Event received\r\n");
    }
}

void COMMS_pushAlarm(uint8_t level, char* message, int32_t value){
    //the whole alarm (level, value, text and its NUL) has to fit into one MIN frame
    size_t messageLength = strlen(message);
    if(messageLength > MAX_PAYLOAD - sizeof(MIN_ALARM_PAYLOAD_DESCRIPTOR) - 1) messageLength = MAX_PAYLOAD - sizeof(MIN_ALARM_PAYLOAD_DESCRIPTOR) - 1;
    size_t payloadLength = sizeof(MIN_ALARM_PAYLOAD_DESCRIPTOR) + messageLength + 1;
    
    uint8_t * pl = pvPortMalloc(payloadLength);
    if(pl == NULL) return;
    memset(pl, 0, payloadLength);
    
    MIN_ALARM_PAYLOAD_DESCRIPTOR * alarmPayload = (MIN_ALARM_PAYLOAD_DESCRIPTOR *) pl;
    char * alarmMessage = (char *) (&pl[sizeof(MIN_ALARM_PAYLOAD_DESCRIPTOR)]);
    
    alarmPayload->level = level;
    alarmPayload->value = value;
    memcpy(alarmMessage, message, messageLength);
    
    min_send_frame(COMMS_UART, MIN_ID_ALARM, pl, payloadLength);
    vPortFree(pl);
}


uint8_t CMD_testAlarm(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("sends a test alarm with a value\r\nUsage:\r\n\ttestAlarm [alarm priority] [alarm text] ([alarm value])");
            return TERM_CMD_EXIT_SUCCESS;
        }
    }
    
    if(argCount < 2) return TERM_CMD_EXIT_ERROR;
    
    uint8_t level = atoi(args[0]);
    int32_t value = (int32_t) ALARM_NO_VALUE;
    if(argCount >= 3){
        value = atoi(args[2]);
    }
    
    COMMS_pushAlarm(level, args[1], value);
    
    ttprintf("Sent alarm: priority %d, text \"%s\", value %d%s (length = %d)\r\n", level, args[1], value, (value == (int32_t) ALARM_NO_VALUE) ? " (no value)" : "", sizeof(MIN_ALARM_PAYLOAD_DESCRIPTOR) + strlen(args[1]) + 1);
    
    return TERM_CMD_EXIT_SUCCESS;
}

void DHCP_enable(uint8_t active){
    dhcpEnable = active;
}

uint8_t DHCP_enabled(){
    return dhcpEnable;
}

eDHCPCallbackAnswer_t xApplicationDHCPHook( eDHCPCallbackPhase_t eDHCPPhase, uint32_t ulIPAddress ){
    
eDHCPCallbackAnswer_t eReturn;

  /* This hook is called in a couple of places during the DHCP process, as
  identified by the eDHCPPhase parameter. */
    switch( eDHCPPhase ){
        case eDHCPPhasePreDiscover  :
        /* A DHCP discovery is about to be sent out.  eDHCPContinue is
        returned to allow the discovery to go out.

        If eDHCPUseDefaults had been returned instead then the DHCP process
        would be stopped and the statically configured IP address would be
        used.

        If eDHCPStopNoChanges had been returned instead then the DHCP
        process would be stopped and whatever the current network
        configuration was would continue to be used. */
        if(dhcpEnable){
            eReturn = eDHCPContinue;
        }else{
            eReturn = eDHCPStopNoChanges;
        }
        break;

    case eDHCPPhasePreRequest  :
      /* An offer has been received from the DHCP server, and the offered
      IP address is passed in the ulIPAddress parameter.  Convert the
      offered and statically allocated IP addresses to 32-bit values. */
      
        /* The sub-domains don?t match, so continue with the DHCP
        process so the offered IP address is used. */
        eReturn = eDHCPContinue;
 
      break;

    default :
      /* Cannot be reached, but set eReturn to prevent compiler warnings
      where compilers are disposed to generating one. */
      eReturn = eDHCPContinue;
      break;
  }

  return eReturn;
}

static void help_ifconfig(TERMINAL_HANDLE * handle){
    ttprintf("\teth0 [ip]\r\n");
    ttprintf("\tnetmask [netmask]\r\n");
    ttprintf("\tgw [gateway]\r\n");
    ttprintf("\tdhcp\r\n");
}

uint8_t CMD_ifconfig(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    uint32_t ip;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            help_ifconfig(handle);
            return TERM_CMD_EXIT_SUCCESS;
        }
        if(strcmp(args[currArg], "eth0") == 0){
            if(++currArg<argCount){
                dhcpEnable = pdFALSE;                      
                ip=FreeRTOS_inet_addr(args[currArg]);
                if(ip){
                    FreeRTOS_SetIPAddress(ip);
                }else{
                    help_ifconfig(handle);
                    return TERM_CMD_EXIT_SUCCESS;
                }
            }else{
               help_ifconfig(handle);
               return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "netmask") == 0){
            if(++currArg<argCount){
                dhcpEnable = pdFALSE;
                ip=FreeRTOS_inet_addr(args[currArg]);
                if(ip){
                    FreeRTOS_SetNetmask(ip);
                }else{
                    help_ifconfig(handle);
                    return TERM_CMD_EXIT_SUCCESS;
                }
            }else{
                help_ifconfig(handle);
                return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "gw") == 0){
            if(++currArg<argCount){
                dhcpEnable = pdFALSE;
                ip=FreeRTOS_inet_addr(args[currArg]);
                if(ip){
                    FreeRTOS_SetGatewayAddress(ip);
                }else{
                    help_ifconfig(handle);
                    return TERM_CMD_EXIT_SUCCESS;
                }
            }else{
                help_ifconfig(handle);
                return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "dhcp") == 0){
            dhcpEnable = pdTRUE;
            vDHCPProcess(pdTRUE);
        }
    }
    
    uint32_t ulIPAddress, ulNetMask, ulGatewayAddress, ulDNSServerAddress;
    char buff[16];
    FreeRTOS_GetAddressConfiguration(&ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress);
    ttprintf("eth0\r\x1b[%dCLink type: Ethernet  HWaddr %02x:%02x:%02x:%02x:%02x:%02x\r\n", 7, MAC_ADDRESS[0], MAC_ADDRESS[1], MAC_ADDRESS[2], MAC_ADDRESS[3], MAC_ADDRESS[4], MAC_ADDRESS[5]);
    FreeRTOS_inet_ntoa(ulIPAddress, buff);
    ttprintf("\x1b[%dCinet addr: %s ", 7, buff); 
    FreeRTOS_inet_ntoa(ulNetMask, buff);
    ttprintf("Mask: %s\r\n", buff);
    FreeRTOS_inet_ntoa(ulGatewayAddress, buff);
    ttprintf("\x1b[%dCgateway: %s ", 7, buff);
    FreeRTOS_inet_ntoa(ulDNSServerAddress, buff);
    ttprintf("dns: %s\r\n\n", buff);
    
    return TERM_CMD_EXIT_SUCCESS;
}