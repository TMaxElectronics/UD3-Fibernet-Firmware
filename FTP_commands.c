/*
 * The commands of the FTP server (FTP.c). Each one is a TTerm command: FTP.c splits the control connection into
 * lines and runs them on the list FTP_registerCommands fills. The handle's port is the client.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "FTP_private.h"
#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "ff.h"
#include "System.h"
#include "FS.h"
#include "FiberComms.h"
#include "Boot.h"

static int FTP_generateDirlistEntry(FILINFO * fno, char * dst, size_t dstSize);

//FTP arguments may contain spaces (FTP doesn't quote them), so we glue the arguments TTerm split up back together.
//TTerm replaced every space between two arguments with a NUL: all of them become spaces again, also several in a row
static void FTP_joinArgs(uint8_t argCount, char ** args){
    uint8_t currArg = 1;
    for(;currArg < argCount; currArg++){
        char * gap = args[currArg] - 1;
        while(gap > args[currArg - 1] && *gap == 0) *(gap--) = ' ';
    }
}

//The path argument of a command, resolved against the client's working directory (it can contain ".." and ".").
//Allocated with pvPortMalloc, the caller frees it. NULL only if memory ran out.
static char * FTP_resolvePath(FTP_ClientHandle_t * client, uint8_t argCount, char ** args){
    FTP_joinArgs(argCount, args);
    return FS_newCWD(client->cwdPath, args[0]);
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
 * FTP User and Pass:
 * Clients send them, so the dialogue is answered, but there is no login: the server is meant for a closed network
 * and every command works without one. Neither the name nor the password is looked at or stored.
 */
static uint8_t FTP_USER(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount != 1){
        ttprintf("501 Syntax error in parameters\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;
    client->userNameGiven = 1;
    ttprintf("331 User name okay, need password\r\n");

    return TERM_CMD_EXIT_SUCCESS;
}

//requires the USER verb to be sent beforehand
static uint8_t FTP_PASS(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;
    if(argCount != 1 || !client->userNameGiven){
        ttprintf("503 Send USER first\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    client->userNameGiven = 0;
    ttprintf("230 User logged in\r\n");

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
    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;
    ttprintf("221 Bye\r\n");
    client->state = FTP_DISCONNECTED;
    return TERM_CMD_EXIT_SUCCESS;
}

/*
 * FTP PWD:
 * prints the current working directory
 */
static uint8_t FTP_PWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;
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
    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;
    client->clientAddr.sin_port = FreeRTOS_htons((numbers[4] * 256) + numbers[5]);
    client->clientAddr.sin_addr = FreeRTOS_inet_addr_quick(numbers[0], numbers[1], numbers[2], numbers[3]);

    ttprintf("200 PORT command successful\r\n");

    return TERM_CMD_EXIT_SUCCESS;
}

static uint8_t FTP_LIST(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    FRESULT res;
    DIR dir;
    char * buffer = pvPortMalloc(ipconfigTCP_MSS);
    FILINFO * fno = pvPortMalloc(sizeof(FILINFO));
    size_t currPacketLength = 0;
    unsigned sendOk = pdTRUE;

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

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
        ttprintf("550 Can't open the directory: %s (%d)\r\n", FS_errorText(res), res);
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

static uint8_t FTP_CWD(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing directory name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * newCWD = FTP_resolvePath(client, argCount, args);

    //check if the new path is valid
    DIR temp;
    FRESULT res = f_opendir(&temp, newCWD);
    if(res == FR_OK){
        f_closedir(&temp);

        //update the cwd Path in the FTP_ClientHandle_t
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //assuming that the parent directory always exists, just check if we actually went back one
    if(FS_dirUp(client->cwdPath) == 0){
        ttprintf("550 Already in the root directory\r\n");
    }else{
        ttprintf("250 Directory changed\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

//The reply to a file that could not be opened for reading: "not found" as before, anything else with its reason
static void FTP_printOpenError(TERMINAL_HANDLE * handle, FRESULT res){
    if(res == FR_NO_FILE || res == FR_NO_PATH || res == FR_INVALID_NAME || res == FR_INT_ERR){
        //(FR_INT_ERR: the file system library gave no reason)
        ttprintf("550 File not found\r\n");
    }else{
        ttprintf("550 Can't open the file: %s (%d)\r\n", FS_errorText(res), res);
    }
}

//CRC-32 as zlib and Ethernet calculate it (polynomial 0xEDB88320, start and final XOR 0xFFFFFFFF), four bits at a
//time with a table of 16 entries. Start with crc = 0 and pass the result on for the next block
static uint32_t FTP_crc32(uint32_t crc, const uint8_t * data, size_t length){
    static const uint32_t table[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
    };
    crc = ~crc;
    while(length--){
        crc ^= *data++;
        crc = table[crc & 0x0f] ^ (crc >> 4);
        crc = table[crc & 0x0f] ^ (crc >> 4);
    }
    return ~crc;
}

//bytes read from the card at a time for XCRC: whole sectors, which FatFs reads straight into the buffer
#define FTP_CRC_BUFFER_SIZE 1024

/*
 * FTP XCRC <file>
 * The CRC-32 of a file on the card, so that a client can check an upload without reading the file back:
 * "250 <CRC, 8 hex digits> <size in bytes>". Not standardised, format in docs/ftp-xcrc.md
 */
static uint8_t FTP_XCRC(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * filePath = FTP_resolvePath(client, argCount, args);

    FRESULT res = FR_OK;
    FIL* file = FS_open(filePath, FA_READ, &res);
    vPortFree(filePath);
    if(!file){
        if(res == FR_DISK_ERR || res == FR_NOT_READY || res == FR_NOT_ENABLED){
            ttprintf("451 Read error: %s (%d)\r\n", FS_errorText(res), res);
        }else{
            FTP_printOpenError(handle, res);
        }
        return TERM_CMD_EXIT_SUCCESS;
    }

    uint8_t * buffer = (xPortGetFreeHeapSize() < FTP_TRANSFER_MIN_FREE_HEAP) ? NULL : pvPortMalloc(FTP_CRC_BUFFER_SIZE);
    if(buffer == NULL){
        f_close(file);
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    uint32_t crc = 0;
    uint32_t size = 0;
    UINT numRead;
    while(1){
        res = f_read(file, buffer, FTP_CRC_BUFFER_SIZE, &numRead);
        if(res != FR_OK || numRead == 0) break;
        crc = FTP_crc32(crc, buffer, numRead);
        size += numRead;
    }

    f_close(file);
    vPortFree(buffer);

    if(res != FR_OK){
        ttprintf("451 Read error: %s (%d)\r\n", FS_errorText(res), res);
    }else{
        ttprintf("250 %08X %u\r\n", crc, size);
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * filePath = FTP_resolvePath(client, argCount, args);

    //open it
    FIL* file = FS_open(filePath, FA_READ, &res);
    vPortFree(filePath);
    if(!file){
        FTP_printOpenError(handle, res);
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
        ttprintf("451 Read error: %s (%d)\r\n", FS_errorText(res), res);
    }else{
        ttprintf("226 Transfer complete\r\n");
    }

    return TERM_CMD_EXIT_SUCCESS;
}

//Progress of FLASH on the control connection: lines of a multi-line reply ("211-..."), which end with the
//"211 Finished" of the command. Clients that don't know them skip them (docs/ftp-flash-progress.md)
static void FTP_flashProgress(BOOT_PHASE phase, uint32_t done, uint32_t total, void * context){
    TERMINAL_HANDLE * handle = (TERMINAL_HANDLE *) context;
    ttprintf("211-PROGRESS %s %u %u\r\n", (phase == BOOT_PHASE_ENTER) ? "enter" : "write", done, total);
}

static uint8_t FTP_FLASH(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount == 0){
        ttprintf("504 Missing file name\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * filePath = FTP_resolvePath(client, argCount, args);

    //the result of the flash itself is written to /UD3_flash.log
    BOOT_RESULT res = BOOT_flashUD3WithProgress(filePath, NULL, FTP_flashProgress, handle);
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
        case BOOT_RESULT_BUSY:
            ttprintf("450 Another flash is running\r\n");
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * filePath = FTP_resolvePath(client, argCount, args);

    //open the file for writing, replacing an old one
    FIL* file = FS_open(filePath, FA_WRITE | FA_CREATE_ALWAYS, &res);
    vPortFree(filePath);
    if(!file){
        if(res == FR_INT_ERR){
            //the file system library gave no reason
            ttprintf("550 Can't create the file\r\n");
        }else{
            ttprintf("550 Can't create the file: %s (%d)\r\n", FS_errorText(res), res);
        }
        return TERM_CMD_EXIT_SUCCESS;
    }
    res = FR_OK;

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
        ttprintf("550 Write error: %s (%d)\r\n", FS_errorText(res), res);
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    FILINFO * fno = pvPortMalloc(sizeof(FILINFO));
    if(fno == NULL){
        ttprintf("451 Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }

    //the path may contain spaces and is relative to the working directory
    char * dirPath = FTP_resolvePath(client, argCount, args);

    //check if the directory even exists
    res = f_opendir(&dir, dirPath);
    if(res != FR_OK){
        vPortFree(dirPath);
        vPortFree(fno);
        ttprintf("550 Can't open the directory: %s (%d)\r\n", FS_errorText(res), res);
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
        ttprintf("550 Can't remove the directory: %s (%d)\r\n", FS_errorText(res), res);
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * dirPath = FTP_resolvePath(client, argCount, args);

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
        ttprintf("550 Can't create the directory: %s (%d)\r\n", FS_errorText(res), res);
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

    FTP_ClientHandle_t * client = (FTP_ClientHandle_t *) handle->port;

    //the path may contain spaces and is relative to the working directory
    char * filePath = FTP_resolvePath(client, argCount, args);

    //check if the file exists
    FIL* file = FS_open(filePath, FA_READ, &res);
    if(!file){
        vPortFree(filePath);
        FTP_printOpenError(handle, res);
        return TERM_CMD_EXIT_SUCCESS;
    }
    f_close(file);

    //and kill it
    res = f_unlink(filePath);
    if(res != FR_OK){
        ttprintf("550 Can't delete the file: %s (%d)\r\n", FS_errorText(res), res);
    }else{
        ttprintf("250 File deleted\r\n");
    }

    //finally clean up the mess
    vPortFree(filePath);

    return TERM_CMD_EXIT_SUCCESS;
}

void FTP_registerCommands(TermCommandDescriptor * head){
    TERM_addCommand(FTP_SYST,       "SYST", 0, 0, head);
    TERM_addCommand(FTP_PASS,       "PASS", 0, 0, head);
    TERM_addCommand(FTP_USER,       "USER", 0, 0, head);
    TERM_addCommand(FTP_AUTH,       "AUTH", 0, 0, head);
    TERM_addCommand(FTP_FEAT,       "FEAT", 0, 0, head);
    TERM_addCommand(FTP_PWD ,       "PWD",  0, 0, head);
    TERM_addCommand(FTP_TYPE,       "TYPE", 0, 0, head);
    TERM_addCommand(FTP_PASV,       "PASV", 0, 0, head);
    TERM_addCommand(FTP_PORTCMD,    "PORT", 0, 0, head);
    TERM_addCommand(FTP_LIST,       "LIST", 0, 0, head);
    TERM_addCommand(FTP_CWD,        "CWD",  0, 0, head);
    TERM_addCommand(FTP_CDUP,       "CDUP", 0, 0, head);
    TERM_addCommand(FTP_RETR,       "RETR", 0, 0, head);
    TERM_addCommand(FTP_XCRC,       "XCRC", 0, 0, head);
    TERM_addCommand(FTP_MKD,        "MKD",  0, 0, head);
    TERM_addCommand(FTP_RMD,        "RMD",  0, 0, head);
    TERM_addCommand(FTP_STOR,       "STOR", 0, 0, head);
    TERM_addCommand(FTP_DELE,       "DELE", 0, 0, head);
    TERM_addCommand(FTP_FLASH,      "FLASH", 0, 0, head);
    TERM_addCommand(FTP_QUIT,       "QUIT", 0, 0, head);
    TERM_addCommand(FTP_NOOP,       "NOOP", 0, 0, head);
}
