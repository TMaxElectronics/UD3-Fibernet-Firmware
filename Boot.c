/*
 * UD3 bootloader: writes a .cyacd image to the UD3.
 */

#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "TTerm.h"
#include "FS.h"
#include "ff.h"
#include "Boot.h"
#include "SerialLink.h"
#include "cybtldr_parse.h"
#include "cybtldr_command.h"
#include "communication_api.h"
#include "cybtldr_api.h"
#include "FiberComms.h"
#include "min.h"
#include "min_id.h"

#define BUFFER_SIZE 600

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

//cuts the line ending (CR LF or LF alone) off a line read with f_gets, returns the length that remains
static uint32_t BOOT_stripLineEnd(char * line){
    uint32_t length = strlen(line);
    while(length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r')) line[--length] = 0;
    return length;
}

/*
 * Writes a .cyacd image to the UD3: puts the UD3 into its bootloader and runs the Cypress bootloader host with the file.
 * A file that doesn't start with the header line of a .cyacd image is refused before anything is sent to the UD3.
 * The progress and result are written to /UD3_flash.log. Returns BOOT_RESULT_DONE once the flash has run (whatever its
 * result, see the log; *flashResult gets the CYRET code if it isn't NULL), or why it couldn't be started
 * (BOOT_RESULT_BUSY: a flash started by another task is still running).
 */
static BOOT_RESULT BOOT_runFlash(const char * path, uint16_t * flashResult);

//set while a flash runs: the serial link, the Cypress host's state and the log file exist only once
static volatile unsigned BOOT_flashRunning = 0;

BOOT_RESULT BOOT_flashUD3(const char * path, uint16_t * flashResult){
    //only one flash at a time
    taskENTER_CRITICAL();
    unsigned busy = BOOT_flashRunning;
    BOOT_flashRunning = 1;
    taskEXIT_CRITICAL();
    if(busy) return BOOT_RESULT_BUSY;
    
    BOOT_RESULT result = BOOT_runFlash(path, flashResult);
    
    BOOT_flashRunning = 0;
    return result;
}

static BOOT_RESULT BOOT_runFlash(const char * path, uint16_t * flashResult){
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
    
    //look at the file first: the UD3 is only touched if it starts with the header of a .cyacd image
    if(f_gets(buffer, BUFFER_SIZE, fp) != 0){
        lineLen = BOOT_stripLineEnd(buffer);
        err = CyBtldr_ParseHeader(lineLen ,(unsigned char *)buffer , &siliconID , &siliconRev ,&packetChkSumType);
    }else{
        err = CYRET_ERR_EOF;
    }
    
    CyBtldr_CommunicationsData comm1;
    comm1.OpenConnection = &BOOT_commOpen;
	comm1.CloseConnection = &BOOT_commClose;
	comm1.ReadData = &BOOT_commRead;
	comm1.WriteData =&BOOT_commWrite;
	comm1.MaxTransferSize =255;
    
    if(err==CYRET_SUCCESS){
        //tell the UD3 to restart into its bootloader. These are plain frames, which the UD3 accepts without a MIN handshake
        min_send_frame(COMMS_UART, MIN_ID_SOCKET, (uint8_t *) BOOT_socketFrame, sizeof(BOOT_socketFrame));
        min_send_frame(COMMS_UART, MIN_ID_TERM, (uint8_t *) BOOT_terminalFrame, sizeof(BOOT_terminalFrame) - 1);
        
        vTaskDelay(pdMS_TO_TICKS(3000));
        
        //from now on the UART carries the raw bootloader protocol
        SERIAL_enterRawMode();
        
        CyBtldr_SetCheckSumType((CyBtldr_ChecksumType)packetChkSumType);
        f_printf(log, "Opened CYACD, found silicon ID: %u, silicon rev: %u\r\n", siliconID, siliconRev);
        err = CyBtldr_StartBootloadOperation(&comm1 ,siliconID, siliconRev ,&blVer);
        f_printf(log, "Opened connection res: %u blVer: %u\r\n", err, blVer);
		while((err == CYRET_SUCCESS)&& ( f_gets(buffer, BUFFER_SIZE, fp) !=  0 ))
		{
            /* Get the string length for the line and strip the line ending (CR LF or LF) */
			lineLen = BOOT_stripLineEnd(buffer);
            
            //an empty line (usually at the end of the file) is not a row
            if(lineLen == 0) continue;
			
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
        
        //back to MIN frames
        SERIAL_leaveRawMode();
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
    
    if(flashResult != NULL) *flashResult = err;
    return BOOT_RESULT_DONE;
}

uint8_t CMD_boot(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    if(argCount==0 || strcmp(args[0], "-?") == 0){
        ttprintf("writes a .cyacd image to the UD3\r\nUsage:\r\n\tboot [file]\r\nThe result is written to %s\r\n", BOOT_LOG_PATH);
        return TERM_CMD_EXIT_SUCCESS;
    }
    
    //the name is relative to the terminal's working directory, as for cat and cd
    char * filePath = FS_newCWD(handle->cwdPath, args[0]);
    if(filePath == NULL){
        ttprintf("Out of memory\r\n");
        return TERM_CMD_EXIT_SUCCESS;
    }
    
    uint16_t flashResult = 0;
    switch(BOOT_flashUD3(filePath, &flashResult)){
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
            ttprintf("Can't open \"%s\"\r\n", filePath);
            break;
        case BOOT_RESULT_NO_LOG:
            ttprintf("Can't create %s\r\n", BOOT_LOG_PATH);
            break;
        case BOOT_RESULT_BUSY:
            ttprintf("Another flash is running\r\n");
            break;
        default:
            ttprintf("Out of memory\r\n");
            break;
    }
    
    vPortFree(filePath);
    return TERM_CMD_EXIT_SUCCESS;
}

