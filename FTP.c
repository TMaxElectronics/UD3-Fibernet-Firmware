#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "FTP.h"
#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "ff.h"
#include "System.h"
#include "FS.h"
#include "FiberComms.h"
#include "TTerm_AC.h"
#include "Boot.h"

#define FTP_SERVER_PORT 21
#define FTP_DATA_PORT 20

#define FTP_PERMISSION_ROOT 0xaa
#define FTP_PERMISSION_ANONYMOUS 0xee
#define FTP_PERMISSION_NONE 0

//timeouts of the data connection (send, receive and connect)
#define FTP_DATA_TIMEOUT_MS 5000
//a transfer is given up if no data could be sent or received for this long
#define FTP_TRANSFER_STALL_MS 10000
//how often we try to bind the data socket to port 20 (the last data socket might still be being freed)
#define FTP_BIND_ATTEMPTS 5
//how often we try to open the data connection
#define FTP_CONNECT_ATTEMPTS 2

//buffer for the replies on the control connection
#define FTP_PRINT_BUFFER_SIZE 256

static TermCommandDescriptor FTP_cmdListHead = {.nextCmd = 0};
unsigned FTP_cmdsAdded = 0;
static const TickType_t xReceiveTimeOut = pdMS_TO_TICKS(10000);
static const TickType_t xDataTimeOut = pdMS_TO_TICKS(FTP_DATA_TIMEOUT_MS);

typedef enum{
    FTP_DISCONNECTED = 0,
    FTP_CONNECTED = 1,
    FTP_AUTHENTICATED = 2,
}FTP_STATE;

typedef struct{
    FTP_STATE state;
    char * currUSRBuffer;
    uint8_t privilegeLevel;
    Socket_t clientRX;
    Socket_t clientTX;
    struct freertos_sockaddr clientAddr;
    char * cwdPath;

}FTP_CLIENT_HANDLE;

static uint32_t print(void * port, char * format, ...);
static void FTP_clientTask(void *pvParameters);
static void FTP_runLine(TERMINAL_HANDLE * handle, char * line, uint16_t length);
static uint8_t FTP_errorPrinter(TERMINAL_HANDLE * handle, uint32_t retCode);
static void FTP_closeTranferSocket(FTP_CLIENT_HANDLE * client);
static unsigned FTP_openTranferSocket(FTP_CLIENT_HANDLE * client);
static int FTP_generateDirlistEntry(FILINFO * fno, char * dst, size_t dstSize);
static void FTP_joinArgs(uint8_t argCount, char ** args);
static unsigned FTP_sendAll(Socket_t socket, const uint8_t * data, size_t length);
static uint8_t FTP_SYST(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_PASS(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_USER(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_AUTH(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_FEAT(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_PWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_TYPE(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_PASV(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_PORTCMD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_LIST(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_CWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_CDUP(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_MKD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_RMD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_STOR(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_RETR(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_DELE(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_FLASH(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_QUIT(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
static uint8_t FTP_NOOP(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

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
        TERM_addCommand(FTP_SYST,       "SYST", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_PASS,       "PASS", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_USER,       "USER", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_AUTH,       "AUTH", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_FEAT,       "FEAT", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_PWD ,       "PWD",  0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_TYPE,       "TYPE", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_PASV,       "PASV", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_PORTCMD,    "PORT", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_LIST,       "LIST", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_CWD,        "CWD",  0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_CDUP,       "CDUP", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_RETR,       "RETR", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_MKD,        "MKD",  0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_RMD,        "RMD",  0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_STOR,       "STOR", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_DELE,       "DELE", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_FLASH,      "FLASH", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_QUIT,       "QUIT", 0, 0, &FTP_cmdListHead);
        TERM_addCommand(FTP_NOOP,       "NOOP", 0, 0, &FTP_cmdListHead);
    }

	while(1){
        //wait for a connection
		xConnectedSocket = FreeRTOS_accept( xListeningSocket, &xClient, &xSize );

        //accept returns NULL on a timeout
        if(xConnectedSocket == NULL || xConnectedSocket == FREERTOS_INVALID_SOCKET) continue;

        //initialise the client handle
        FTP_CLIENT_HANDLE * newClient = pvPortMalloc(sizeof(FTP_CLIENT_HANDLE));
        if(newClient == NULL){
            FreeRTOS_closesocket(xConnectedSocket);
            continue;
        }
        memset(newClient, 0, sizeof(FTP_CLIENT_HANDLE));
        newClient->state = FTP_CONNECTED;
        newClient->clientRX = xConnectedSocket;
        newClient->clientTX = 0;

        //set the timeouts for the newly created socket
        FreeRTOS_setsockopt(newClient->clientRX, 0, FREERTOS_SO_RCVTIMEO, &xReceiveTimeOut, sizeof(xReceiveTimeOut));
        FreeRTOS_setsockopt(newClient->clientRX, 0, FREERTOS_SO_SNDTIMEO, &xReceiveTimeOut, sizeof(xReceiveTimeOut));

        //create the terminal handle with the FTP_CLIENT_HANDLE as the port, and disable text echo
        TERMINAL_HANDLE * term = TERM_createNewHandle(print, (void *) newClient, 0, &FTP_cmdListHead, FTP_errorPrinter, "FTP");
        if(term == NULL){
            FreeRTOS_closesocket(xConnectedSocket);
            vPortFree(newClient);
            continue;
        }

        //create the task that will take care of the new client. Needs a lot of stack because of FatFs :(
        if(xTaskCreate(FTP_clientTask, "FTP Client", configMINIMAL_STACK_SIZE + 150, (void *) term, tskIDLE_PRIORITY + 1, NULL) != pdPASS){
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
static uint32_t print(void * port, char * format, ...){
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
    if(length >= FTP_PRINT_BUFFER_SIZE) length = FTP_PRINT_BUFFER_SIZE - 1;

    if(length > 0) FreeRTOS_send(((FTP_CLIENT_HANDLE *) port)->clientRX, buff, length, 0);

    vPortFree(buff);

    return length;
}

static void FTP_clientTask(void *pvParameters){
    //convert the parameter pointer back to the correct types
    TERMINAL_HANDLE * handle = (TERMINAL_HANDLE *) pvParameters;
    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //initialise the current working directory path
    client->cwdPath = pvPortMalloc(2);
	uint8_t * rxBuffer = (uint8_t *) pvPortMalloc(ipconfigTCP_MSS);
    //the command line being received
    char * line = (char *) pvPortMalloc(TERM_INPUTBUFFER_SIZE);
    uint16_t lineLength = 0;

    if(client->cwdPath != NULL && rxBuffer != NULL && line != NULL){
        memcpy(client->cwdPath, "/", 2);

        //tell the world that we have a new client
        COMMS_eventHook(FTP_CLIENT_CONNECTED);

        //print the welcome message
        print((void*) client, "220 Fibernet FTP server ready\r\n");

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
                        if(lineLength > 0){
                            line[lineLength] = 0;
                            FTP_runLine(handle, line, lineLength);
                            lineLength = 0;
                        }
                    }else if(lineLength < TERM_INPUTBUFFER_SIZE - 1){
                        line[lineLength++] = c;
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
    if(client->currUSRBuffer != 0) vPortFree(client->currUSRBuffer);
    vPortFree(client->cwdPath);
    vPortFree(client);

    //destroy the terminal handle
    TERM_destroyHandle(handle);

    //and finally kill ourselves, nice
	vTaskDelete(NULL);
    while(1);
}

//FTP arguments may contain spaces (FTP doesn't quote them), so we glue the arguments TTerm split up back together
static void FTP_joinArgs(uint8_t argCount, char ** args){
    uint8_t currArg = 1;
    for(;currArg < argCount; currArg++){
        *(args[currArg] - 1) = ' ';
    }
}

/*
 * FTP Auth:
 * Requests the server to establish an encrypted connection
 */
static uint8_t FTP_AUTH(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    //we don't support encryption
    ttprintf("530 Encryption is not supported\r\n");
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP User:
 * provides the username for the session
 */
static uint8_t FTP_USER(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 1){
        ttprintf("501 Syntax error in parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //store the username until we get the PASS command
    char * tempUsr = pvPortMalloc(strlen(args[0]) + 1);
    if(tempUsr == NULL){
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }
    strcpy(tempUsr, args[0]);

    //a second USER replaces the first one
    if(client->currUSRBuffer != 0) vPortFree(client->currUSRBuffer);
    client->currUSRBuffer = tempUsr;
    ttprintf("331 User name okay, need password\r\n");

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP Pass:
 * Provides the password for the user.
 * It requires the USER verb to be sent beforehand
 */
static uint8_t FTP_PASS(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;
    if(argCount != 1 || client->currUSRBuffer == 0){
        ttprintf("503 Send USER first\r\n");
        client->privilegeLevel = FTP_PERMISSION_NONE;
        return TERM_CMD_EXIT_SUCCESS;
    }

    //check if the client is logging in as the bootMaster, if so we elevate the permissions to FTP_PERMISSION_ROOT
    if(strcmp(client->currUSRBuffer, "bootMaster") == 0 && strcmp(args[0], "ud3789") == 0){
        client->privilegeLevel = FTP_PERMISSION_ROOT;
    }else{
        client->privilegeLevel = FTP_PERMISSION_ANONYMOUS;
    }
    client->state = FTP_AUTHENTICATED;

    ttprintf("230 User logged in\r\n");

    //free the username buffer
    vPortFree(client->currUSRBuffer);
    client->currUSRBuffer = 0;

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP SYST:
 * get system information
 */
static uint8_t FTP_SYST(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    ttprintf("215 UNIX Type: L8 (FreeRTOS on a PIC32MX)\r\n");
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP FEAT:
 * get features... that we don't have
 */
static uint8_t FTP_FEAT(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    ttprintf("211 No features\r\n");
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP NOOP:
 * does nothing
 */
static uint8_t FTP_NOOP(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    ttprintf("200 OK\r\n");
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP QUIT:
 * ends the session, the client task closes the connection
 */
static uint8_t FTP_QUIT(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;
    ttprintf("221 Bye\r\n");
    client->state = FTP_DISCONNECTED;
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP PWD:
 * prints the current working directory
 */
static uint8_t FTP_PWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;
    ttprintf("257 \"%s\"\r\n", client->cwdPath);
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP TYPE:
 * requests a change of the connection type. We only support ASCII and binary at the moment
 */
static uint8_t FTP_TYPE(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 1){
        ttprintf("503 Syntax error in parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    if(strcmp(args[0], "I") == 0 || strcmp(args[0], "A") == 0){
        ttprintf("200 Type set\r\n");
    }else{
        ttprintf("504 Type not supported\r\n");
    }
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP PASV:
 * requests change to passive mode, which I'm too lazy to implement...
 * I mean who would want to upgrade their tesla coils firmware from outside the network anyway?
 */
static uint8_t FTP_PASV(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    ttprintf("504 Passive mode not supported, use PORT\r\n");
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP PORT:
 * provide the server with the IP address and port for the data socket
 */
static uint8_t FTP_PORTCMD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 1){
        ttprintf("503 Syntax error in parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //separate the argument into the individual numbers of the address and port
    char * currPtr = args[0];
    uint8_t numbers[6];
    uint8_t currPos = 0;
    for(;currPos < 6; currPos++){
        char * temp = strchr(currPtr, ',');
        if(temp == 0){
            if(currPos == 5) numbers[currPos++] = atoi(currPtr);
            break;
        }
        *temp = 0;
        numbers[currPos] = atoi(currPtr);
        currPtr = temp + 1;
        if(*currPtr == 0) break;
    }

    //check that we actually got all the info we need
    if(currPos < 6){
        ttprintf("503 Syntax error in parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //update the parameters of the client handle
    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;
    client->clientAddr.sin_port = FreeRTOS_htons((numbers[4] * 256) + numbers[5]);
    client->clientAddr.sin_addr = FreeRTOS_inet_addr_quick(numbers[0], numbers[1], numbers[2], numbers[3]);

    ttprintf("200 PORT command successful\r\n");

    return TERM_CMD_EXIT_SUCCESS;
}

//sends all of the data, retrying as long as the client takes some of it. Returns pdFALSE if the transfer failed
static unsigned FTP_sendAll(Socket_t socket, const uint8_t * data, size_t length){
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
static uint8_t FTP_LIST(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FRESULT res;
    DIR dir;
    char * buffer = pvPortMalloc(ipconfigTCP_MSS);
    FILINFO * fno = pvPortMalloc(sizeof(FILINFO));
    size_t currPacketLength = 0;
    unsigned sendOk = pdTRUE;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    if(buffer == NULL || fno == NULL){
        vPortFree(buffer);
        vPortFree(fno);
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //try to open the data socket
    if(!FTP_openTranferSocket(client)){
        vPortFree(buffer);
        vPortFree(fno);
        ttprintf("550 couldn't open data socket\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //start parsing the current directory
    res = f_opendir(&dir, client->cwdPath);                       /* Open the directory */
    if(res == FR_OK){
        ttprintf("150 Opening data connection for directory list\r\n");
        while(sendOk){
            //read the next entry
            res = f_readdir(&dir, fno);

            //check if it is valid, and not hidden
            if (res != FR_OK || fno->fname[0] == 0) break;
            if(fno->fattrib & (AM_HID | AM_SYS)) continue;

            //generate a new entry string and append it to the list. If it doesn't fit anymore, send what we have and try again
            int entryLength = FTP_generateDirlistEntry(fno, &buffer[currPacketLength], ipconfigTCP_MSS - currPacketLength);
            if(entryLength >= (int) (ipconfigTCP_MSS - currPacketLength) && currPacketLength > 0){
                sendOk = FTP_sendAll(client->clientTX, (uint8_t *) buffer, currPacketLength);
                currPacketLength = 0;
                entryLength = FTP_generateDirlistEntry(fno, buffer, ipconfigTCP_MSS);
            }

            //an entry that doesn't even fit into an empty buffer is cut off (snprintf terminated it)
            if(entryLength < 0) entryLength = 0;
            if(entryLength >= (int) (ipconfigTCP_MSS - currPacketLength)) entryLength = ipconfigTCP_MSS - currPacketLength - 1;
            currPacketLength += entryLength;
        }
        //clean up and send the last buffer
        f_closedir(&dir);
        if(sendOk && currPacketLength > 0) sendOk = FTP_sendAll(client->clientTX, (uint8_t *) buffer, currPacketLength);

        //close the data connection before the reply, so the client has all data once it sees the 226
        FTP_closeTranferSocket(client);
        if(sendOk){
            ttprintf("226 Transfer complete\r\n");
        }else{
            ttprintf("426 Connection closed; transfer aborted\r\n");
        }
    }else{
        FTP_closeTranferSocket(client);
        ttprintf("550 Can't open the directory (%d)\r\n", res);
    }

    //clean up even more
    vPortFree(buffer);
    vPortFree(fno);

    return TERM_CMD_EXIT_SUCCESS;
}

//generate a unix style directory list item, but without the time stuff
//for reference: https://www.ibm.com/support/knowledgecenter/ssw_ibm_i_74/rzaiq/rzaiqrzaiqfdrtu.htm
//returns what snprintf returns: the length the entry needs, which is >= dstSize if it didn't fit
static int FTP_generateDirlistEntry(FILINFO * fno, char * dst, size_t dstSize){

    //is the entry a file or a directory?
    char type = '-';
    if(fno->fattrib & AM_DIR) type = 'd';

    //yeah the permissions are constant for now...
    char permissions[] = "rw-rw-rw-";

    //                   mode lnk own  grp  siz name
    return snprintf(dst, dstSize, "%c%s %4d %-8d %-8d %8d %s\r\n", type, permissions, 1, 1337, 6077, fno->fsize, fno->fname);
}

//opens the data socket to the client, with the parameters specified in the PORT command
static unsigned FTP_openTranferSocket(FTP_CLIENT_HANDLE * client){
    if(client->clientTX != 0) return pdFALSE; //socket is already open

    uint8_t attempt = 0;
    for(;attempt < FTP_CONNECT_ATTEMPTS; attempt++){
        Socket_t socket = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);
        if(socket == FREERTOS_INVALID_SOCKET) return pdFALSE;

        //the receive timeout is also the connect timeout
        FreeRTOS_setsockopt(socket, 0, FREERTOS_SO_RCVTIMEO, &xDataTimeOut, sizeof(xDataTimeOut));
        FreeRTOS_setsockopt(socket, 0, FREERTOS_SO_SNDTIMEO, &xDataTimeOut, sizeof(xDataTimeOut));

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
static void FTP_closeTranferSocket(FTP_CLIENT_HANDLE * client){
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
static uint8_t FTP_CWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing directory name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble the argument string, as FTP doesn't use ""
    FTP_joinArgs(argCount, args);

    //generate the new CWD path. This can include this like ../ and ./
    char * newCWD = FS_newCWD(client->cwdPath, args[0]);

    //check if the new path is valid
    DIR temp;
    FRESULT res = f_opendir(&temp, newCWD);
    if(res == FR_OK){
        f_closedir(&temp);

        //update the cwd Path in the FTP_CLIENT_HANDLE
        vPortFree(client->cwdPath);
        client->cwdPath = newCWD;

        ttprintf("250 Directory changed\r\n");
    }else{
        //free the new string, if the path is invalid
        vPortFree(newCWD);
        ttprintf("550 No such directory\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP CDUP
 * go up one directory (same as cd ../)
 */
static uint8_t FTP_CDUP(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 0){
        ttprintf("504 CDUP takes no parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //assuming that the parent directory always exists, just check if we actually went back one
    if(FS_dirUp(client->cwdPath) == 0){
        ttprintf("550 Already in the root directory\r\n");
    }else{
        ttprintf("250 Directory changed\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP RETR
 * get a file
 */
static uint8_t FTP_RETR(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FRESULT res = FR_OK;
    UINT numRead;
    unsigned sendOk = pdTRUE;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble argument string
    FTP_joinArgs(argCount, args);

    //create the path to the file
    char * filePath = FS_newCWD(client->cwdPath, args[0]);

    //open it
    FIL* file = f_open(filePath, FA_READ);
    vPortFree(filePath);
    if(!file){
        ttprintf("550 File not found\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    char * buffer = pvPortMalloc(ipconfigTCP_MSS);
    if(buffer == NULL){
        f_close(file);
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //open the data socket
    if(!FTP_openTranferSocket(client)){
        f_close(file);
        vPortFree(buffer);
        ttprintf("550 couldn't open data socket\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //stream the file's data to the client
    ttprintf("150 Opening data connection\r\n");
    while(1){
        res = f_read(file, buffer, ipconfigTCP_MSS, &numRead);
        if (res != FR_OK || numRead == 0) break;
        sendOk = FTP_sendAll(client->clientTX, (uint8_t *) buffer, numRead);
        if(!sendOk) break;
    }

    //clean up. The data connection is closed before the reply, so the client has all data once it sees the 226
    f_close(file);
    vPortFree(buffer);
    FTP_closeTranferSocket(client);

    if(!sendOk){
        ttprintf("426 Connection closed; transfer aborted\r\n");
    }else if(res != FR_OK){
        ttprintf("451 Read error (%d)\r\n", res);
    }else{
        ttprintf("226 Transfer complete\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

static uint8_t FTP_FLASH(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble argument string and resolve it like the other file commands do
    FTP_joinArgs(argCount, args);
    char * filePath = FS_newCWD(client->cwdPath, args[0]);

    //the result of the flash itself is written to /UD3_flash.log
    BOOT_RESULT res = BOOT_flashUD3(filePath, NULL);
    vPortFree(filePath);

    switch(res){
        case BOOT_RESULT_DONE:
            ttprintf("211 Finished\r\n");
            break;
        case BOOT_RESULT_NO_FILE:
            ttprintf("550 File not found\r\n");
            break;
        case BOOT_RESULT_NO_LOG:
            ttprintf("550 Can't create the log file\r\n");
            break;
        default:
            ttprintf("451 Out of memory\r\n");
            break;
    }

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP STOR
 * write a file
 */
static uint8_t FTP_STOR(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FRESULT res = FR_OK;
    UINT numWritten;
    unsigned receiveOk = pdTRUE;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble argument string
    FTP_joinArgs(argCount, args);

    //create the path to the file
    char * filePath = FS_newCWD(client->cwdPath, args[0]);

    //open the file for writing, replacing an old one
    FIL* file = f_open(filePath, FA_WRITE | FA_CREATE_ALWAYS);
    vPortFree(filePath);
    if(!file){
        ttprintf("550 Can't create the file\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    char * buffer = pvPortMalloc(ipconfigTCP_MSS);
    if(buffer == NULL){
        f_close(file);
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    ttprintf("150 Ready to receive data\r\n");

    //open the data socket
    if(!FTP_openTranferSocket(client)){
        f_close(file);
        vPortFree(buffer);
        ttprintf("550 couldn't open data socket\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //stream data from the client and write it to the file. recv returns 0 on a timeout and < 0 once the client has
    //closed the connection, which marks the end of the file
    TickType_t lastProgress = xTaskGetTickCount();
    while(1){
        int32_t numRead = FreeRTOS_recv(client->clientTX, buffer, ipconfigTCP_MSS, 0);
        if(numRead < 0) break;
        if(numRead == 0){
            if((xTaskGetTickCount() - lastProgress) > pdMS_TO_TICKS(FTP_TRANSFER_STALL_MS)){
                receiveOk = pdFALSE;
                break;
            }
            continue;
        }
        lastProgress = xTaskGetTickCount();

        res = f_write(file, buffer, numRead, &numWritten);
        if(res != FR_OK) break;
        if(numWritten != (UINT) numRead){
            //the card is full
            res = FR_DENIED;
            break;
        }
    }

    //clean up. The data connection is closed before the reply
    FRESULT closeRes = f_close(file);
    if(res == FR_OK) res = closeRes;
    vPortFree(buffer);
    FTP_closeTranferSocket(client);

    if(!receiveOk){
        ttprintf("426 Connection timed out; transfer aborted\r\n");
    }else if(res == FR_DENIED){
        ttprintf("452 Not enough space on the SD card\r\n");
    }else if(res != FR_OK){
        ttprintf("550 Write error (%d)\r\n", res);
    }else{
        ttprintf("226 Transfer complete\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP RMD
 * removes a directory
 */
static uint8_t FTP_RMD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing directory name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FRESULT res;
    DIR dir;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    FILINFO * fno = pvPortMalloc(sizeof(FILINFO));
    if(fno == NULL){
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //reassemble argument string
    FTP_joinArgs(argCount, args);

    char * dirPath = FS_newCWD(client->cwdPath, args[0]);

    //check if the directory even exists
    res = f_opendir(&dir, dirPath);
    if(res != FR_OK){
        vPortFree(dirPath);
        vPortFree(fno);
        ttprintf("550 No such directory (%d)\r\n", res);
        return TERM_CMD_EXIT_SUCCESS;
    }

    //check if the directory is empty
    res = f_readdir(&dir, fno);
    unsigned notEmpty = (res == FR_OK && fno->fname[0] != 0);
    f_closedir(&dir);
    vPortFree(fno);
    if(notEmpty){
        vPortFree(dirPath);
        ttprintf("550 Directory is not empty\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //remove it
    res = f_unlink(dirPath);
    if(res != FR_OK){
        ttprintf("550 Can't remove the directory (%d)\r\n", res);
    }else{
        ttprintf("250 Directory removed\r\n");
    }

    //clean up
    vPortFree(dirPath);

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP MKD
 * creates a directory
 */
static uint8_t FTP_MKD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing directory name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FRESULT res;
    DIR dir;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble argument string
    FTP_joinArgs(argCount, args);

    char * dirPath = FS_newCWD(client->cwdPath, args[0]);

    //check if the directory exists
    res = f_opendir(&dir, dirPath);
    if(res == FR_OK){
        f_closedir(&dir);
        vPortFree(dirPath);
        ttprintf("550 Directory already exists\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //create it
    res = f_mkdir(dirPath);
    if(res != FR_OK){
        ttprintf("550 Can't create the directory (%d)\r\n", res);
    }else{
        ttprintf("250 Directory created\r\n");
    }

    vPortFree(dirPath);

    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP DELE
 * deletes a file
 */
static uint8_t FTP_DELE(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FRESULT res;

    FTP_CLIENT_HANDLE * client = (FTP_CLIENT_HANDLE *) handle->port;

    //reassemble argument string
    FTP_joinArgs(argCount, args);

    char * filePath = FS_newCWD(client->cwdPath, args[0]);

    //check if the file exists
    FIL* file = f_open(filePath, FA_READ);
    if(!file){
        vPortFree(filePath);
        ttprintf("550 File not found\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }
    f_close(file);

    //and kill it
    res = f_unlink(filePath);
    if(res != FR_OK){
        ttprintf("550 Can't delete the file (%d)\r\n", res);
    }else{
        ttprintf("250 File deleted\r\n");
    }

    //finally clean up the mess
    vPortFree(filePath);

    return TERM_CMD_EXIT_SUCCESS;
}
