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
#include "min.h"
#include "LAN9250.h"
#include "SerialLink.h"
#include "min_id.h"
#include "TTerm.h"
#include "UD3.h"
#include "Boot.h"
#include "TTerm_cwd.h"
#include "FiberTerm.h"
#include "semphr.h"
#include "task.h"
#include "UdpLink.h"
#include "NetConfig.h"
#include "LED.h"
#include "version_info.h"
#include "FS.h"
#include "diskio.h"

struct min_context * COMMS_UDP;
struct min_context * COMMS_UART;
//one mutex per MIN context, see min_tx_lock()
static SemaphoreHandle_t udpTxMutex;
static SemaphoreHandle_t uartTxMutex;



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
    TERM_addCommand(CMD_version, "version", "firmware version and hardware", 0, &TERM_defaultList);
    TERM_addCommand(CMD_linkstat, "linkstat", "error counters of the links to the UD3 and the PC", 0, &TERM_defaultList);
    TERM_addCommand(CMD_boot, "boot", "Bootloader", 0, &TERM_defaultList);
    TERM_addCommand(CMD_echo, "echo", "echo echo", 0, &TERM_defaultList);
    
    FIBER_termInit();
}

static void COMMS_forwardToClient(uint8_t * min_payload, uint16_t len_payload){
    UDP_countTxFrame(len_payload);
    //we got a valid transport frame from the UD3, so we send it on to the PC
    UDP_sendToLastClient(min_payload, len_payload);
    LED_minPacketReceivedHook();
    vPortFree(min_payload); //the data is copied by the send function so we can free it here
}

//handle incoming MIN frames (except for transport frames from UDP as those are forwarded immediately)
void min_application_handler(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port){
    //every valid frame from the UD3 shows that it is alive
    if(port == COMMS_UART) UD3_frameReceived();
    
    if(!UD3_isReady()){
        if(UD3_handleStartupFrame(min_id, min_payload, len_payload, port)) return;
    }else{
        if(UD3_handleMonitorFrame(min_id, min_payload, len_payload, port)) return;
    }
    
    if(min_id == MIN_ID_FORWARD){ //frame needs to be forwarded
        if(port == COMMS_UDP){
            //we should never actually get here
            if(SERIAL_isRawMode()){
                vPortFree(min_payload);
            }else{
                SERIAL_queBuffer(min_payload, len_payload, 1);
                LED_ethPacketReceivedHook();
            }
        }else if(port == COMMS_UART){
            //we got a valid transport frame from the UD3, so we send it on to the PC
            COMMS_forwardToClient(min_payload, len_payload);
        }
    }else{
        
        switch(min_id){
            case MIN_ID_DEBUG:
                //Keys for our terminal: from the UD3 ("debug fn" there) or straight from the PC. Both type into the
                //same terminal
                FIBER_termFeed(min_payload, len_payload);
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
        if(SERIAL_isRawMode()){
            //The UART carries the UD3's bootloader protocol (Boot.c). The UD3 can't read MIN frames now, and one
            //in the middle of the protocol makes the flash fail: drop the frame (alarms, events, terminal output)
            vPortFree(ctx->tx_data_buffer);
        }else{
            SERIAL_queBuffer(ctx->tx_data_buffer, ctx->tx_data_position, 1);
        }
    }else{
        UDP_sendToLastClient(ctx->tx_data_buffer, ctx->tx_data_position);
        vPortFree(ctx->tx_data_buffer);
    }
    ctx->tx_data_position = 0;
    ctx->tx_data_buffer = 0;
}

void COMMS_sendDebugText(const char * text, uint32_t length){
    //The UART carries the bootloader protocol while the UD3 is flashed (min_tx_finished would drop the frames)
    unsigned toUD3 = !SERIAL_isRawMode();
    unsigned toClient = UDP_clientReachable();
    
    uint32_t sent = 0;
    while(sent < length){
        uint32_t chunk = length - sent;
        if(chunk > MAX_PAYLOAD) chunk = MAX_PAYLOAD;
        if(toUD3) min_send_frame(COMMS_UART, MIN_ID_DEBUG, (uint8_t *) &text[sent], chunk);
        if(toClient) min_send_frame(COMMS_UDP, MIN_ID_DEBUG, (uint8_t *) &text[sent], chunk);
        sent += chunk;
    }
}

static void COMMS_pushEvent(Event_t evt){
    min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) &evt, sizeof(Event_t));
}

void COMMS_eventHook(Event_t evt){
    char cBuffer[NETCFG_IP_TEXT_SIZE];
    
    COMMS_pushEvent(evt);
    char buffer[50];
    
    switch(evt){
        case ETH_INIT_FAIL:
            COMMS_pushAlarm(ALARM_PRIO_CRITICAL, "Fibernet initialization failed: LAN9250 could not be initialized, retrying", ALARM_NO_VALUE);
            TERM_printDebug(TERM_handle, "LAN9250 initialization failed!\r\n");
            break;
            
        case ETH_INIT_DONE:
            COMMS_pushAlarm(ALARM_PRIO_INFO, "LAN9250 initialization complete", ALARM_NO_VALUE);
            TERM_printDebug(TERM_handle, "LAN9250 initialized\r\n");
            break;
            
        case ETH_LINK_UP:
            TERM_printDebug(TERM_handle, "link up\r\n");
            break;
            
        case ETH_LINK_DOWN:
            TERM_printDebug(TERM_handle, "link down\r\n");
            break;
            
        case ETH_DHCP_SUCCESS:
            NETCFG_getIpText(cBuffer);
            char * string;
            if(NETCFG_isDhcpEnabled()){
                string = "DHCP";
            }else{
                string = "IP";
            }
            snprintf(buffer,sizeof(buffer),"%s Successful (IP=%s)",string, cBuffer);
            COMMS_pushAlarm(ALARM_PRIO_INFO, buffer, ALARM_NO_VALUE);
            TERM_printDebug(TERM_handle, "%s Successful (IP=%s)\r\n",string, cBuffer);
            break;
            
        case ETH_DHCP_FAIL:
            NETCFG_getIpText(cBuffer);
            TERM_printDebug(TERM_handle, "DHCP Failed - reverted to defaults (IP=%s)\r\n", cBuffer);
            break;
            
        case FS_CARD_CONNECTED:
            TERM_printDebug(TERM_handle, "SD card connected\r\n");
            break;
            
        case FS_CARD_REMOVED:
            TERM_printDebug(TERM_handle, "SD card removed\r\n");
            break;
            
        case FTP_CLIENT_CONNECTED:
            TERM_printDebug(TERM_handle, "FTP client connected\r\n");
            break;
            
        case FTP_CLIENT_DISCONNECTED:
            TERM_printDebug(TERM_handle, "FTP client disconnected\r\n");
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

static void COMMS_printRxStats(TERMINAL_HANDLE * handle, const char * name, const struct min_rx_stats * stats){
    ttprintf("%s frames %u, end byte errors %u, checksum errors %u, stuffing errors %u, cut frames %u, too long %u, no buffer %u\r\n", name,
            stats->frames, stats->end_byte_errors, stats->checksum_errors, stats->stuff_errors, stats->cut_frames, stats->too_long, stats->no_buffer);
}

//The counters that tell where frames get lost or damaged, all since the start of the Fibernet
//The SD card: what the FS task knows, and the driver's error counters with the last error (if the driver has them)
static void COMMS_printSdState(TERMINAL_HANDLE * handle){
    static const char * const stages[] = {"?", "the card stayed busy", "the card refused the command", "no data came from the card", "the card did not accept the data"};
    FsState_t fs;
    SdDiag_t sd;
    FS_getState(&fs);
    const char * state = !fs.present ? "no card" : (fs.lost ? "LOST after an error, trying to initialise it again" : (fs.ready ? "ready" : "not initialised"));
    
    if(disk_ioctl(0, SD_DIAG_IOCTL, &sd) != RES_OK){
        ttprintf("SD card:      %s, mounted %u times, lost %u times (this driver has no error counters)\r\n", state, fs.mounts, fs.lostCount);
        return;
    }
    ttprintf("SD card:      %s, mounted %u times, lost %u times; read errors %u, write errors %u, recovered %u, not recovered %u, SPI overflows %u\r\n",
            state, fs.mounts, fs.lostCount, sd.readErrors, sd.writeErrors, sd.recoveries, sd.recoveriesFailed, sd.spiOverflows);
    if(sd.readErrors + sd.writeErrors != 0){
        ttprintf("SD last error: %s sector %u, command %u: %s (answer 0x%02x)\r\n", sd.lastWasWrite ? "writing" : "reading", sd.lastSector,
                sd.lastCommand, stages[sd.lastStage <= 4 ? sd.lastStage : 0], sd.lastValue);
    }
}

uint8_t CMD_linkstat(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 2 && strcmp(args[0], "rxprio") == 0 && args[1][0] >= '0' && args[1][0] <= '3' && args[1][1] == 0){
        //for comparing on the board: 3 is what the firmware sets, 1 is what the UART library sets by itself
        SERIAL_setRxDmaPriority(args[1][0] - '0');
    }else if(argCount != 0){
        ttprintf("shows the error counters of the links to the UD3 (UART) and to the PC (UDP)\r\nUsage:\r\n\tlinkstat\r\n\tlinkstat rxprio [0-3]\tsets the priority of the UART's receive DMA channel (3 = highest)\r\n");
        return (strcmp(args[0], "-?") == 0) ? TERM_CMD_EXIT_SUCCESS : TERM_CMD_EXIT_ERROR;
    }
    
    const SerialStats_t * serial = SERIAL_getStats();
    uint32_t sent, failed;
    UDP_getSendCounts(&sent, &failed);
    UdpDiag_t udp;
    UDP_getDiag(&udp);
    const ConnStats_t * conn = UDP_getStats();
    const EthStats_t * eth = ETH_getStats();
    char client[16] = "none yet";
    if(udp.haveClient) FreeRTOS_inet_ntoa(udp.clientAddress, client);
    
    COMMS_printRxStats(handle, "MIN from UD3:", &COMMS_UART->rx_stats);
    //(transport frames from the PC are passed on to the UD3 as they are, they don't show here)
    COMMS_printRxStats(handle, "MIN from PC: ", &COMMS_UDP->rx_stats);
    ttprintf("UART receive: bytes %u, overruns %u, framing errors %u, DMA errors %u, most bytes waiting %u, DMA priority %u\r\n",
            serial->rxBytes, serial->rxOverruns, serial->rxFramingErrors, serial->rxDmaErrors, serial->rxMaxPending, SERIAL_getRxDmaPriority());
    ttprintf("UART send:    buffers %u, timeouts %u, dropped (queue full) %u, dropped (no memory) %u\r\n",
            serial->txBuffers, serial->txTimeouts, serial->txQueueFull, serial->txNoMemory);
    ttprintf("UDP send:     datagrams %u, refused by the IP stack %u, dropped (no client yet) %u, dropped (no link) %u\r\n", sent, failed, udp.txNoClient, udp.txNoLink);
    ttprintf("UDP receive:  datagrams %u, not MIN %u, dropped (UD3 in bootloader mode) %u, FIND questions %u, answered %u\r\n",
            conn->rxPacketsTotal, udp.rxNotMin, udp.rxDroppedRaw, conn->findPacketsTotal, udp.findAnswers);
    ttprintf("UDP client:   %s port %u, changes %u\r\n", client, udp.haveClient ? udp.clientPort : 0, udp.clientChanges);
    ttprintf("Ethernet:     received %u, damaged %u, no buffer %u, not for us %u, IP queue full %u, sent %u, not sent %u\r\n",
            eth->rxFrames, eth->rxErrorFrames, eth->rxNoBuffer, eth->rxNotForUs, eth->rxQueueFull, eth->txFrames, eth->txFailed);
    ttprintf("Heap:         free %u, lowest %u\r\n", xPortGetFreeHeapSize(), xPortGetMinimumEverFreeHeapSize());
    COMMS_printSdState(handle);
    
    return TERM_CMD_EXIT_SUCCESS;
}

//What this firmware is (the same values as in the discovery reply, version_info.h) and the hardware it runs on
uint8_t CMD_version(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 0){
        ttprintf("shows the firmware's version and the hardware\r\nUsage:\r\n\tversion\r\n");
        return (strcmp(args[0], "-?") == 0) ? TERM_CMD_EXIT_SUCCESS : TERM_CMD_EXIT_ERROR;
    }
    
    const uint8_t * mac = FreeRTOS_GetMACAddress();
    ttprintf("Fibernet firmware %s\r\n", FIBERNET_FW_DESCRIPTION);
    ttprintf("Built %s %s\r\n", FIBERNET_BUILD_DATE, FIBERNET_BUILD_TIME);
    ttprintf("Hardware: %s, MAC %02x:%02x:%02x:%02x:%02x:%02x, SN %s\r\n", FIBERNET_HW_TARGET, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], UD3_getSerial());
    
    return TERM_CMD_EXIT_SUCCESS;
}
