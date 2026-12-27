/*
 * Shared between the FTP server (FTP.c) and its commands (FTP_commands.c). Nothing else includes this.
 */
#ifndef FTP_PRIVATE_INC
#define FTP_PRIVATE_INC

#include <stdint.h>
#include <stddef.h>
#include "FreeRTOS.h"
#include "FreeRTOS_Sockets.h"
#include "TTerm.h"

//a transfer is given up if no data could be sent or received for this long
#define FTP_TRANSFER_STALL_MS 10000
//Free heap below which FTP refuses new work. Running out of heap stops the whole board (vApplicationMallocFailedHook),
//and the IP stack takes the buffer of every packet from the same heap, so FTP leaves a reserve instead of trying.
//A client costs about 5.8 KB while it is connected (task stack 1200, socket 408, its two stream buffers 1000 + 1160,
//receive buffer 1160, terminal and line buffer), a transfer about 3 KB on top of the file and buffer the command
//already holds (socket 408, send buffer 2 * 1160 or receive buffer 1000)
#define FTP_CLIENT_MIN_FREE_HEAP 8000
#define FTP_TRANSFER_MIN_FREE_HEAP 5000

typedef enum{
    FTP_DISCONNECTED = 0,
    FTP_CONNECTED = 1,
}FTP_STATE;

typedef struct{
    FTP_STATE state;
    uint8_t userNameGiven;      //USER was sent, PASS may follow (there is no login behind it, see FTP_USER)
    Socket_t clientRX;
    Socket_t clientTX;
    struct freertos_sockaddr clientAddr;
    char * cwdPath;

}FTP_ClientHandle_t;

//adds the FTP commands to the command list the clients' terminals run on
void FTP_registerCommands(TermCommandDescriptor * head);

//opens the data socket to the client, with the parameters specified in the PORT command
unsigned FTP_openTranferSocket(FTP_ClientHandle_t * client);
//closes the data socket, if one is opened. Any data still queued is sent before the connection is closed
void FTP_closeTranferSocket(FTP_ClientHandle_t * client);
//sends all of the data, retrying as long as the client takes some of it. Returns pdFALSE if the transfer failed
unsigned FTP_sendAll(Socket_t socket, const uint8_t * data, size_t length);

#endif
