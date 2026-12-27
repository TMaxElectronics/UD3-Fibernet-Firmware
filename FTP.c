/*
 * FTP server: the listening task, one task per client, the line runner on a TTerm command list, the replies on the
 * control connection and the data connection. The commands themselves are in FTP_commands.c.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "FTP.h"
#include "FTP_private.h"
#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "ff.h"
#include "FiberComms.h"
#include "TTerm_AC.h"

//timeouts of the data connection (send, receive and connect)
#define FTP_DATA_TIMEOUT_MS 5000
//send buffer and send window of a data connection, in segments
#define FTP_DATA_TX_SEGMENTS 2
//how often we try to bind the data socket to port 20 (the last data socket might still be being freed)
#define FTP_BIND_ATTEMPTS 5
//how often we try to open the data connection
#define FTP_CONNECT_ATTEMPTS 2
//Free heap below which FTP refuses new work. Running out of heap stops the whole board (vApplicationMallocFailedHook),
//and the IP stack takes the buffer of every packet from the same heap, so FTP leaves a reserve instead of trying.
//A client costs about 5.8 KB while it is connected (task stack 1200, socket 408, its two stream buffers 1000 + 1160,
//receive buffer 1160, terminal and line buffer), a transfer about 3 KB on top of the file and buffer the command
//already holds (socket 408, send buffer 2 * 1160 or receive buffer 1000)
#define FTP_CLIENT_MIN_FREE_HEAP 8000
#define FTP_TRANSFER_MIN_FREE_HEAP 5000

//buffer for the replies on the control connection: the longest one is PWD with the longest path FatFs handles
#define FTP_PRINT_BUFFER_SIZE (FF_MAX_LFN + 1 + 32)

static TermCommandDescriptor FTP_cmdListHead = {.nextCmd = 0};
unsigned FTP_cmdsAdded = 0;
static const TickType_t xReceiveTimeOut = pdMS_TO_TICKS(10000);
static const TickType_t xDataTimeOut = pdMS_TO_TICKS(FTP_DATA_TIMEOUT_MS);

static uint32_t FTP_print(void * port, char * format, ...);
static void FTP_clientTask(void *pvParameters);
static void FTP_runLine(TERMINAL_HANDLE * handle, char * line, uint16_t length);
static uint8_t FTP_errorPrinter(TERMINAL_HANDLE * handle, uint32_t retCode);

void FTP_task(void * params){
    //setup the server socket and start listening

    struct freertos_sockaddr xClient, xServAddress;
    Socket_t xListeningSocket, xConnectedSocket;
    socklen_t xSize = sizeof(xClient);
    const BaseType_t xBacklog = 20;

    memset(&xServAddress, 0, sizeof(xServAddress));

	xListeningSocket = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);

	configASSERT(xListeningSocket != FREERTOS_INVALID_SOCKET);
	FreeRTOS_setsockopt(xListeningSocket, 0, FREERTOS_SO_RCVTIMEO, &xReceiveTimeOut, sizeof(xReceiveTimeOut));
	xServAddress.sin_port = FreeRTOS_htons(FTP_SERVER_PORT);

	FreeRTOS_bind(xListeningSocket, &xServAddress, sizeof(xServAddress));
	FreeRTOS_listen(xListeningSocket, xBacklog);

    //if the ftp commands aren't added yet, do so now
    //the FTP runs a TTerm console in the background to interpret the commands
    if(!FTP_cmdsAdded){
        FTP_cmdsAdded = 1;
        FTP_registerCommands(&FTP_cmdListHead);
    }

	while(1){
        //wait for a connection
		xConnectedSocket = FreeRTOS_accept( xListeningSocket, &xClient, &xSize );

        //accept returns NULL on a timeout
        if(xConnectedSocket == NULL || xConnectedSocket == FREERTOS_INVALID_SOCKET) continue;

        //no room for another client: it sees the connection closed, the ones we have go on
        if(xPortGetFreeHeapSize() < FTP_CLIENT_MIN_FREE_HEAP){
            FreeRTOS_closesocket(xConnectedSocket);
            continue;
        }

        //initialise the client handle
        FTP_ClientHandle_t * newClient = pvPortMalloc(sizeof(FTP_ClientHandle_t));
        if(newClient == NULL){
            FreeRTOS_closesocket(xConnectedSocket);
            continue;
        }
        memset(newClient, 0, sizeof(FTP_ClientHandle_t));
        newClient->state = FTP_CONNECTED;
        newClient->clientRX = xConnectedSocket;
        newClient->clientTX = 0;

        //set the timeouts for the newly created socket
        FreeRTOS_setsockopt(newClient->clientRX, 0, FREERTOS_SO_RCVTIMEO, &xReceiveTimeOut, sizeof(xReceiveTimeOut));
        FreeRTOS_setsockopt(newClient->clientRX, 0, FREERTOS_SO_SNDTIMEO, &xReceiveTimeOut, sizeof(xReceiveTimeOut));

        //create the terminal handle with the FTP_ClientHandle_t as the port, and disable text echo
        TERMINAL_HANDLE * term = TERM_createNewHandle(FTP_print, (void *) newClient, 0, &FTP_cmdListHead, FTP_errorPrinter, "FTP");
        if(term == NULL){
            FreeRTOS_closesocket(xConnectedSocket);
            vPortFree(newClient);
            continue;
        }

        //create the task that will take care of the new client. Needs a lot of stack because of FatFs :(
        if(xTaskCreate(FTP_clientTask, APP_TASK_FTP_CLIENT_NAME, APP_TASK_FTP_CLIENT_STACK, (void *) term, APP_TASK_FTP_CLIENT_PRIO, NULL) != pdPASS){
            FreeRTOS_closesocket(xConnectedSocket);
            TERM_destroyHandle(term);
            vPortFree(newClient);
        }
	}
}

//a custom error printing routine, that sends FTP status codes
static uint8_t FTP_errorPrinter(TERMINAL_HANDLE * handle, uint32_t retCode){
    switch(retCode){
        case TERM_CMD_EXIT_NOT_FOUND:
            ttprintf("502 Command not implemented\r\n");
            break;
        case TERM_CMD_EXIT_ERROR:
            ttprintf("501 Syntax error\r\n");
            break;
    }
    return 0;
}

//Runs one command line: "COMMAND arg arg...", the arguments split as TTerm does
static void FTP_runLine(TERMINAL_HANDLE * handle, char * line, uint16_t length){
    uint16_t cmdLength = 0;
    while(cmdLength < length && line[cmdLength] != ' ') cmdLength++;
    TermCommandDescriptor * cmd = TERM_findCMDFromName(&FTP_cmdListHead, line, cmdLength);
    if(cmd == NULL || cmd->function == NULL){
        FTP_errorPrinter(handle, TERM_CMD_EXIT_NOT_FOUND);
        return;
    }

    uint16_t argCount = TERM_countArgs(line, length);
    if(argCount == TERM_ARGS_ERROR_STRING_LITERAL){
        //a quotation mark without its partner (TTerm reports that once its missing "return" is fixed; a FAT file
        //name can't contain one anyway)
        FTP_errorPrinter(handle, TERM_CMD_EXIT_ERROR);
        return;
    }
    char ** args = NULL;
    if(argCount != 0){
        args = pvPortMalloc(sizeof(char *) * argCount);
        if(args == NULL){
            FTP_errorPrinter(handle, TERM_CMD_EXIT_ERROR);
            return;
        }
        TERM_seperateArgs(line, length, args);
    }

    uint8_t retCode = (*cmd->function)(handle, argCount, args);
    FTP_errorPrinter(handle, retCode);
    if(args != NULL) vPortFree(args);
}

//TTerm compatible print function to send data to the client
static uint32_t FTP_print(void * port, char * format, ...){
    va_list arg;
    va_start(arg, format);

    char * buff = pvPortMalloc(FTP_PRINT_BUFFER_SIZE);
    if(buff == NULL){
        va_end(arg);
        return 0;
    }

    int length = vsnprintf(buff, FTP_PRINT_BUFFER_SIZE, format, arg);
    va_end(arg);

    if(length < 0) length = 0;
    if(length >= FTP_PRINT_BUFFER_SIZE){
        //cut off. A reply has to end with CR LF, or the client waits for the rest forever
        length = FTP_PRINT_BUFFER_SIZE - 1;
        buff[length - 2] = '\r';
        buff[length - 1] = '\n';
    }

    if(length > 0) FreeRTOS_send(((FTP_ClientHandle_t *) port)->clientRX, buff, length, 0);

    vPortFree(buff);

    return length;
}

static void FTP_clientTask(void *pvParameters){
    //convert the parameter pointer back to the correct types
    TERMINAL_HANDLE * handle = (TERMINAL_HANDLE *) pvParameters;
    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //initialise the current working directory path
    client->cwdPath = pvPortMalloc(2);
	uint8_t * rxBuffer = (uint8_t *) pvPortMalloc(ipconfigTCP_MSS);
    //the command line being received
    char * line = (char *) pvPortMalloc(TERM_INPUTBUFFER_SIZE);
    uint16_t lineLength = 0;
    unsigned lineTooLong = 0;

    if(client->cwdPath != NULL && rxBuffer != NULL && line != NULL){
        memcpy(client->cwdPath, "/", 2);

        //tell the world that we have a new client
        COMMS_eventHook(FTP_CLIENT_CONNECTED);

        //print the welcome message
        FTP_print((void*) client, "220 Fibernet FTP server ready\r\n");

        //loop as long as the client is connected and hasn't sent QUIT
        while(client->state != FTP_DISCONNECTED){
            int32_t byteCount = FreeRTOS_recv(client->clientRX, rxBuffer, ipconfigTCP_MSS, 0);

            if(byteCount > 0){
                /* Lines are run here, in this task, one after the other. TTerm's input processing would start a task
                 * per command (TTerm_config.h), and a command the client sends right after a reply could get lost
                 * while the previous command's task ends. */
                for(int32_t i = 0; i < byteCount && client->state != FTP_DISCONNECTED; i++){
                    char c = (char) rxBuffer[i];
                    if(c == '\r' || c == '\n'){
                        if(lineTooLong){
                            //don't run the part that fitted: it would work on another file than the one named
                            FTP_print((void*) client, "500 Line too long\r\n");
                        }else if(lineLength > 0){
                            line[lineLength] = 0;
                            FTP_runLine(handle, line, lineLength);
                        }
                        lineLength = 0;
                        lineTooLong = 0;
                    }else if(lineLength < TERM_INPUTBUFFER_SIZE - 1){
                        line[lineLength++] = c;
                    }else{
                        lineTooLong = 1;
                    }
                }
            }else if(byteCount < 0){
                //if we get a < 0 byteCount back, we have had an error and can't continue
                break;
            }
        }

        //tell the world that we are going to kill ourselves
        COMMS_eventHook(FTP_CLIENT_DISCONNECTED);
    }

    //close the transfer socket if one is still open (this can theoretically never happen)
    FTP_closeTranferSocket(client);

    //begin a graceful shutdown of our socket
	FreeRTOS_shutdown( client->clientRX, FREERTOS_SHUT_RDWR);

    //wait for the connection to be closed
    if(rxBuffer != NULL){
        TickType_t xTimeOnShutdown = xTaskGetTickCount();
        while((xTaskGetTickCount() - xTimeOnShutdown) < pdMS_TO_TICKS(1000)){
            if(FreeRTOS_recv(client->clientRX, rxBuffer, ipconfigTCP_MSS, 0) < 0) break;
        }
    }

    //free the buffers and close the socket
	vPortFree(rxBuffer);
	vPortFree(line);
	FreeRTOS_closesocket(client->clientRX);

    //free other leftovers we might have
    vPortFree(client->cwdPath);
    vPortFree(client);

    //destroy the terminal handle
    TERM_destroyHandle(handle);

    //and finally kill ourselves, nice
	vTaskDelete(NULL);
    while(1);
}

//sends all of the data, retrying as long as the client takes some of it. Returns pdFALSE if the transfer failed
unsigned FTP_sendAll(Socket_t socket, const uint8_t * data, size_t length){
    TickType_t lastProgress = xTaskGetTickCount();
    while(length > 0){
        BaseType_t sent = FreeRTOS_send(socket, data, length, 0);
        if(sent > 0){
            data += sent;
            length -= sent;
            lastProgress = xTaskGetTickCount();
        }else if(sent != -pdFREERTOS_ERRNO_ENOSPC && sent != 0){
            //the connection is gone
            return pdFALSE;
        }else if((xTaskGetTickCount() - lastProgress) > pdMS_TO_TICKS(FTP_TRANSFER_STALL_MS)){
            //the send timed out without any progress for too long
            return pdFALSE;
        }
    }
    return pdTRUE;
}

/*
 * FTP LIST:
 * prints a directory list
 */

//opens the data socket to the client, with the parameters specified in the PORT command
unsigned FTP_openTranferSocket(FTP_ClientHandle_t * client){
    if(client->clientTX != 0) return pdFALSE; //socket is already open

    //no room for the socket's buffers: the command answers with its error, the control connection stays
    if(xPortGetFreeHeapSize() < FTP_TRANSFER_MIN_FREE_HEAP) return pdFALSE;

    uint8_t attempt = 0;
    for(;attempt < FTP_CONNECT_ATTEMPTS; attempt++){
        Socket_t socket = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);
        if(socket == FREERTOS_INVALID_SOCKET) return pdFALSE;

        //the receive timeout is also the connect timeout
        FreeRTOS_setsockopt(socket, 0, FREERTOS_SO_RCVTIMEO, &xDataTimeOut, sizeof(xDataTimeOut));
        FreeRTOS_setsockopt(socket, 0, FREERTOS_SO_SNDTIMEO, &xDataTimeOut, sizeof(xDataTimeOut));

#if ipconfigUSE_TCP_WIN == 1
        //Two segments on their way at a time: a PC acknowledges every second segment at once, a single one only after
        //a delay. The receive side stays as it is for all sockets
        WinProperties_t window;
        window.lTxBufSize = FTP_DATA_TX_SEGMENTS * ipconfigTCP_MSS;
        window.lTxWinSize = FTP_DATA_TX_SEGMENTS;
        window.lRxBufSize = ipconfigTCP_RX_BUFFER_LENGTH;
        window.lRxWinSize = 1;
        FreeRTOS_setsockopt(socket, 0, FREERTOS_SO_WIN_PROPERTIES, &window, sizeof(window));
#endif

        //active mode data connections come from port 20. The data socket of the last transfer might still be in the
        //process of being freed, in that case the bind fails for a moment
        struct freertos_sockaddr xSlavAddress;
        memset(&xSlavAddress, 0, sizeof(xSlavAddress));
        xSlavAddress.sin_port = FreeRTOS_htons(FTP_DATA_PORT);

        uint8_t bindAttempt = 0;
        for(;bindAttempt < FTP_BIND_ATTEMPTS; bindAttempt++){
            if(FreeRTOS_bind(socket, &xSlavAddress, sizeof(xSlavAddress)) == 0) break;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        //if it is still not bound, connect binds to a random port, which most clients accept as well

        if(FreeRTOS_connect(socket, &client->clientAddr, sizeof(client->clientAddr)) == 0){
            client->clientTX = socket;
            return pdTRUE;
        }

        //opening the connection failed, clean up and maybe try again
        FreeRTOS_closesocket(socket);
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    client->clientTX = 0;
    return pdFALSE;
}

//closes the data socket, if one is opened. Any data still queued is sent before the connection is closed
void FTP_closeTranferSocket(FTP_ClientHandle_t * client){
    if(client->clientTX == 0) return; //the socket is already closed
    FreeRTOS_shutdown(client->clientTX, FREERTOS_SHUT_RDWR);

    //wait (a limited time) for the client to close its side as well
    uint8_t chicken[64];
    TickType_t start = xTaskGetTickCount();
    while((xTaskGetTickCount() - start) < pdMS_TO_TICKS(FTP_DATA_TIMEOUT_MS)){
        if(FreeRTOS_recv(client->clientTX, chicken, sizeof(chicken), 0) < 0) break;
    }

    FreeRTOS_closesocket(client->clientTX);
    client->clientTX = 0;
}

/*
 * FTP CWD
 * set the current working directory
 */
