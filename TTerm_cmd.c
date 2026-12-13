/*
 * TTerm
 *
 * Copyright (c) 2020 Thorben Zethoff
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#if PIC32 == 1
#include <xc.h>
#endif  
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "TTerm.h"
#include "TTerm_cmd.h"
#include "semphr.h"
#include "stream_buffer.h"
//#include "system.h"
#include "THex.h"
#include "UART.h"
#include "FTP.h"
#include "cybtldr_parse.h"
#include "cybtldr_command.h"
#include "communication_api.h"
#include "cybtldr_api.h"
#include "include/FiberComms.h"
#include "include/ini.h"
#include "min.h"
#include "min_id.h"

uint8_t CMD_testCommandHandler(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    uint8_t returnCode = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("This function is intended for testing. it will list all passed arguments\r\n");
            ttprintf("usage:\r\n\ttest [{option} {value}]\r\n\n\t-aa : adds an argument to the ACL\r\n\n\t-ra : removes an argument from the ACL\r\n\n\t-r  : returns with the given code");
            return TERM_CMD_EXIT_SUCCESS;
        }else if(strcmp(args[currArg], "-r") == 0){
            if(argCount > currArg + 1){
                returnCode = atoi(args[currArg + 1]);
                ttprintf("returning %d (from string \"%s\")\r\n", returnCode, args[currArg + 1]);
                currArg++;
                return returnCode;
            }else{
                ttprintf("usage:\r\ntest -r [return code]\r\n");
                return 0;
            }
        }else if(strcmp(args[currArg], "-ra") == 0){
            if(++currArg < argCount){
                ACL_remove(head, args[currArg]);
                ttprintf("removed \"%s\" from the ACL\r\n", args[currArg]);
                returnCode = TERM_CMD_EXIT_SUCCESS;
            }else{
                ttprintf("missing ACL element value for option \"-ra\"\r\n");
                returnCode = TERM_CMD_EXIT_ERROR;
            }
        }else if(strcmp(args[currArg], "-aa") == 0){
            if(++currArg < argCount){
                char * newString = pvPortMalloc(strlen(args[currArg])+1);
                strcpy(newString, args[currArg]);
                ACL_add(head, newString);
                ttprintf("Added \"%s\" to the ACL\r\n", args[currArg]);
                returnCode = TERM_CMD_EXIT_SUCCESS;
            }else{
                ttprintf("missing ACL element value for option \"-aa\"\r\n");
                returnCode = TERM_CMD_EXIT_ERROR;
            }
        }
    }
    if(returnCode != 0) return returnCode;
    
    ttprintf("Terminal test function called. ArgCount = %d ; Calling user = \"%s\"%s\r\n", argCount, handle->currUserName, (argCount != 0) ? "; \r\narguments={" : "");
    for(currArg = 0;currArg<argCount; currArg++){
        ttprintf("%d:\"%s\"%s\r\n", currArg, args[currArg], (currArg == argCount - 1) ? "\r\n}" : ",");
    }
    return TERM_CMD_EXIT_SUCCESS;
}

uint8_t TERM_testCommandAutoCompleter(TERMINAL_HANDLE * handle, void * params){
    if(params == 0){ 
        handle->autocompleteBufferLength = 0;
        return 0;
    }
    
    AC_LIST_HEAD * list = (AC_LIST_HEAD *) params;
    
    if(list->elementCount == 0){ 
        handle->autocompleteBufferLength = 0;
        return 0;
    }
    
    char * buff = pvPortMalloc(128);
    uint8_t len;
    memset(buff, 0, 128);
    handle->autocompleteStart = TERM_findLastArg(handle, buff, &len);
    
    //TODO use a reasonable size here
    handle->autocompleteBuffer = pvPortMalloc(list->elementCount * sizeof(char *));
    handle->currAutocompleteCount = 0;
    handle->autocompleteBufferLength = TERM_doListAC(list, buff, len, handle->autocompleteBuffer);

    //UART_print("\r\ncompleting \"%s\" (len = %d, matching = %d) will delete until %d\r\n", buff, len, handle->autocompleteBufferLength, handle->autocompleteStart);
        
    vPortFree(buff);
    return handle->autocompleteBufferLength;
}

//declared nowhere in the xc32 headers, but provided by the xc32 libraries
extern void __attribute__((noreturn)) __pic32_software_reset(void);

uint8_t CMD_reset(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    __pic32_software_reset();
    return TERM_CMD_EXIT_SUCCESS;
}


#define BUFFER_SIZE 600
#define BOOT_LOG_PATH "/UD3_flash.log"

//MIN frames that make the UD3 enter its bootloader: open socket 0 with the info "loader"...
static const uint8_t BOOT_socketFrame[] = "\x00\x01" "loader";                 //sent with its NUL (9 bytes)
//...and type Ctrl-C and the "bootloader" command into its terminal
static const uint8_t BOOT_terminalFrame[] = "\x03\r\nbootloader\r\n";            //sent without its NUL (15 bytes)

static const char * BOOT_resultString(uint16_t err){
    switch(err){
        case CYRET_ERR_DEVICE:
            return "The detected device does not match the desired device";
        case CYRET_ERR_VERSION:
            return "The detected bootloader version is not compatible";
        case CYRET_ERR_BTLDR:
            return "The bootloader experienced an error";
        case CYRET_ERR_ROW:
            return "The flash row is not valid";
        case CYRET_SUCCESS:
            return "Finished with no errors";
        default:
            return NULL;
    }
}

/*
 * Writes a .cyacd image to the UD3: puts the UD3 into its bootloader and runs the Cypress bootloader host with the file.
 * The progress and result are written to /UD3_flash.log. Returns BOOT_RESULT_DONE once the flash has run (whatever its
 * result, see the log; *flashResult gets the CYRET code if it isn't NULL), or why it couldn't be started.
 */
BOOT_RESULT BOOT_flashUD3(const char * path, uint16_t * flashResult){
    FIL* fp = f_open(path, FA_READ);
    if(!fp) return BOOT_RESULT_NO_FILE;
    
    FIL* log = f_open(BOOT_LOG_PATH, FA_WRITE | FA_CREATE_ALWAYS);
    if(!log){
        f_close(fp);
        return BOOT_RESULT_NO_LOG;
    }
    
    char* buffer = pvPortMalloc(BUFFER_SIZE);
    unsigned char* rowData = pvPortMalloc(BUFFER_SIZE/2);
    if(buffer == NULL || rowData == NULL){
        vPortFree(buffer);
        vPortFree(rowData);
        f_close(fp);
        f_close(log);
        return BOOT_RESULT_NO_MEMORY;
    }
    
    uint32_t lineLen;
    uint16_t err;
    unsigned char arrayId; 
	unsigned short rowNum;
	unsigned short rowSize; 
	unsigned char checksum ;
	unsigned char checksum2;
    unsigned long siliconID;
	unsigned char siliconRev;
	unsigned char packetChkSumType;
    unsigned long blVer=0;
    
    //tell the UD3 to restart into its bootloader. These are plain frames, which the UD3 accepts without a MIN handshake
    min_send_frame(COMMS_UART, MIN_ID_SOCKET, (uint8_t *) BOOT_socketFrame, sizeof(BOOT_socketFrame));
    min_send_frame(COMMS_UART, MIN_ID_TERM, (uint8_t *) BOOT_terminalFrame, sizeof(BOOT_terminalFrame) - 1);
    
    vTaskDelay(pdMS_TO_TICKS(3000));
    
    //from now on the UART carries the raw bootloader protocol
    UART_bootloader = pdTRUE;
    UART_flush();
    
    if(f_gets(buffer, BUFFER_SIZE, fp) != 0){
        lineLen = strlen(buffer);
        err = CyBtldr_ParseHeader(lineLen ,(unsigned char *)buffer , &siliconID , &siliconRev ,&packetChkSumType);
    }else{
        err = CYRET_ERR_EOF;
    }
    
    CyBtldr_CommunicationsData comm1;
    comm1.OpenConnection = &OpenConnection;
	comm1.CloseConnection = &CloseConnection;
	comm1.ReadData = &ReadData;
	comm1.WriteData =&WriteData;
	comm1.MaxTransferSize =255;
    
    if(err==CYRET_SUCCESS){
        CyBtldr_SetCheckSumType((CyBtldr_ChecksumType)packetChkSumType);
        f_printf(log, "Opened CYACD, found silicon ID: %u, silicon rev: %u\r\n", siliconID, siliconRev);
        err = CyBtldr_StartBootloadOperation(&comm1 ,siliconID, siliconRev ,&blVer);
        f_printf(log, "Opened connection res: %u blVer: %u\r\n", err, blVer);
		while((err == CYRET_SUCCESS)&& ( f_gets(buffer, BUFFER_SIZE, fp) !=  0 ))
		{
            /* Get the string length for the line and strip the CRLF*/
			lineLen =  strlen(buffer);
            if(lineLen >= 2 && buffer[lineLen-2]==0x0d && buffer[lineLen-1]==0x0a){
                buffer[lineLen-2]=0x00;
                lineLen-=2;
            }
			
			/*Parse row data*/
			err = CyBtldr_ParseRowData((unsigned int)lineLen,(unsigned char *)buffer, &arrayId, &rowNum, rowData, &rowSize, &checksum);
            f_printf(log, "Parse res: %u row: %u\r\n", err, rowNum);
			if (CYRET_SUCCESS == err)
            {
				/* Program Row */
				err = CyBtldr_ProgramRow(arrayId, rowNum, rowData, rowSize);
				f_printf(log, "Programm res: %u row: %u\r\n", err, rowNum);
	            if (CYRET_SUCCESS == err)
				{
					/* Verify Row . Check whether the checksum received from bootloader matches
					* the expected row checksum stored in cyacd file*/
					checksum2 = (unsigned char)(checksum + arrayId + rowNum + (rowNum >> 8) + rowSize + (rowSize >> 8));
					err = CyBtldr_VerifyRow(arrayId, rowNum, checksum2);
				}
            }
		}
		/* End Bootloader Operation */
		CyBtldr_EndBootloadOperation();
	}
    
    const char * resultString = BOOT_resultString(err);
    if(resultString != NULL){
        f_printf(log, "%s\r\n", resultString);
    }else{
        f_printf(log, "Unknown error: %u\r\n", err);
    }
   
    vPortFree(buffer);
    vPortFree(rowData);
    f_close(fp);
    f_close(log);
    UART_flush();
    UART_bootloader = pdFALSE;
    
    if(flashResult != NULL) *flashResult = err;
    return BOOT_RESULT_DONE;
}

uint8_t CMD_boot(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount==0 || strcmp(args[0], "-?") == 0){
        ttprintf("writes a .cyacd image to the UD3\r\nUsage:\r\n\tboot [file]\r\nThe result is written to %s\r\n", BOOT_LOG_PATH);
        return TERM_CMD_EXIT_SUCCESS;
    }
    
    uint16_t flashResult = 0;
    switch(BOOT_flashUD3(args[0], &flashResult)){
        case BOOT_RESULT_DONE:{
            const char * resultString = BOOT_resultString(flashResult);
            if(resultString != NULL){
                ttprintf("%s\r\n", resultString);
            }else{
                ttprintf("Unknown error: %u\r\n", flashResult);
            }
            break;
        }
        case BOOT_RESULT_NO_FILE:
            ttprintf("Can't open \"%s\"\r\n", args[0]);
            break;
        case BOOT_RESULT_NO_LOG:
            ttprintf("Can't create %s\r\n", BOOT_LOG_PATH);
            break;
        default:
            ttprintf("Out of memory\r\n");
            break;
    }
    
    return TERM_CMD_EXIT_SUCCESS;
}

uint8_t CMD_help(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("come on do you really need help with help?\r\n");
            return TERM_CMD_EXIT_SUCCESS;
        }
    }
    ttprintf("\r\nTTerm %s\r\n%d Commands available:\r\n\r\n", TERM_VERSION_STRING, handle->cmdListHead->commandLength);
    ttprintf("\x1b[%dC%s\r\x1b[%dC%s\r\n\r\n", 2, "Command:", 19, "Description:");
    TermCommandDescriptor * currCmd = handle->cmdListHead->nextCmd;
    while(currCmd != 0){
        ttprintf("\x1b[%dC%s\r\x1b[%dC%s\r\n", 3, currCmd->command, 20, currCmd->commandDescription);
        currCmd = currCmd->nextCmd;
    }
    return TERM_CMD_EXIT_SUCCESS;
}

uint8_t CMD_cls(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("clears the screen\r\n");
            return TERM_CMD_EXIT_SUCCESS;
        }
    }
    
    TERM_sendVT100Code(handle, _VT100_RESET, 0); TERM_sendVT100Code(handle, _VT100_CURSOR_POS1, 0);
    TERM_printBootMessage(handle);
    
    return TERM_CMD_EXIT_SUCCESS;
}
