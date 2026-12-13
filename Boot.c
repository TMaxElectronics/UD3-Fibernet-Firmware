/*
 * UD3 bootloader (writes a .cyacd image to the UD3) and the terminal banner. Moved out of TTerm_cmd.c when TTerm became
 * the submodule Modules/TTerm.
 */

#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "stream_buffer.h"
#include "TTerm.h"
#include "Boot.h"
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

static const char FIBER_banner1[] = "\r\n   _/    _/  _/_/_/    _/_/_/        _/_/_/_/  _/  _/                            _/      _/              _/      \r\n  _/    _/  _/    _/        _/      _/            _/_/_/      _/_/    _/  _/_/  _/_/    _/    _/_/    _/_/_/_/   ";
static const char FIBER_banner2[] = " _/    _/  _/    _/    _/_/        _/_/_/    _/  _/    _/  _/_/_/_/  _/_/      _/  _/  _/  _/_/_/_/    _/        \r\n_/    _/  _/    _/        _/      _/        _/  _/    _/  _/        _/        _/    _/_/  _/          _/         ";
static const char FIBER_banner3[] = " _/_/    _/_/_/    _/_/_/        _/        _/  _/_/_/      _/_/_/  _/        _/      _/    _/_/_/      _/_/   ";

//TERM_startupText (TTerm_config.h): the banner is longer than one print call may be, so it is printed in parts here
const char * FIBER_printBanner(void * handlePtr){
    TERMINAL_HANDLE * handle = (TERMINAL_HANDLE *) handlePtr;
    ttprintfEcho("\r\n\n\n%s\r\n", FIBER_banner1);
    ttprintfEcho("%s\r\n", FIBER_banner2);
    ttprintfEcho("%s", FIBER_banner3);
    return "";
}
