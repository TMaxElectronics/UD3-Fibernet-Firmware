#ifndef FIBERCOMMS_INC
#define FIBERCOMMS_INC

#include <xc.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "TTerm.h"
#include "AppConfig.h"

#define ALARM_PRIO_INFO       0
#define ALARM_PRIO_WARN       1
#define ALARM_PRIO_ALARM      2
#define ALARM_PRIO_CRITICAL   3
#define ALARM_NO_VALUE        0x80000000

//ID with which min.c hands a complete transport frame to min_application_handler, to be forwarded as it is
#define MIN_ID_FORWARD 0xff

extern struct min_context * COMMS_UDP;
extern struct min_context * COMMS_UART;

typedef enum{
    GET_INFO = 1,   
    ETH_INIT_FAIL = 2,
    ETH_INIT_DONE = 3,
    ETH_LINK_UP = 4,
    ETH_LINK_DOWN = 5,
    ETH_DHCP_SUCCESS = 6,
    ETH_DHCP_FAIL = 7,
    FS_CARD_CONNECTED = 8,
    FS_CARD_REMOVED = 9,
    FTP_CLIENT_CONNECTED = 10,
    FTP_CLIENT_DISCONNECTED = 11,
}Event_t;

typedef struct{
    uint8_t level;
    int32_t value;
}__attribute__((packed)) MIN_ALARM_PAYLOAD_DESCRIPTOR;

void COMMS_init();
void COMMS_eventHook(Event_t evt);
void COMMS_pushAlarm(uint8_t level, char* message, int32_t value);
//Text of the terminal and of the debug prints: sent as plain MIN debug frames (as many as it takes) to the UD3,
//which shows them while its "debug fn" is open and drops them otherwise, and to the PC if one is connected.
//While the UD3 is flashed only the PC gets it
void COMMS_sendDebugText(const char * text, uint32_t length);
uint8_t CMD_testAlarm(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_version(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_linkstat(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
#endif