/*
 * The Fibernet's own firmware update: the SD bootloader (PIC32_SD_BL.X) flashes /boot.hex at a reset and leaves
 * its exit code in TMR2. Here: reading that code, the commands "getBLState" and "verify", checking a .hex file,
 * and marking the boot file as done.
 */
#include <xc.h>
#include <stdint.h>
#include <string.h>

#include "FreeRTOS.h"
#include "TTerm.h"
#include "FS.h"
#include "ff.h"
#include "Bootfile.h"
#include "AppConfig.h"
#include "System.h"
#include "THex.h"

//f_gets (RtosFs with FF_LFN_UNICODE 2 and FF_STRF_ENCODE 3) stops this many bytes before the end of its buffer, to
//have room for a whole UTF-8 sequence. Without the margin the longest record is read in two parts
#define BL_FGETS_MARGIN 4
#define BL_LINE_BUFFER_SIZE (THEX_LINE_BUFFER_SIZE + BL_FGETS_MARGIN)

//the bootloader's exit code (not static: the host tests set it)
uint32_t BL_result;

static const char * BL_BOOTCODES[] = {"BOOTLOADER_EXIT_NOSD", "BOOTLOADER_EXIT_SD_INIT_FAIL", "BOOTLOADER_EXIT_NO_BOOTFILE", "BOOTLOADER_EXIT_INVALID_BOOTFILE", "BOOTLOADER_EXIT_UPDATE_COMPLETE"};

void BL_captureExitCode(void){
    BL_result = TMR2;
    TMR2 = 0;
}

void BL_markBootfileDone(void){
    //the bootloader has flashed /boot.hex (if it was valid), mark it as done so it isn't flashed again.
    //f_rename fails if the target exists, so remove an old one first
    FIL * file = f_open(BL_BOOTFILE_PATH, FA_READ);
    if(file){
        f_close(file);
        f_unlink(BL_BOOTFILE_DONE_PATH);
        f_rename(BL_BOOTFILE_PATH, BL_BOOTFILE_DONE_PATH);
    }
}

uint8_t CMD_getBLState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("shows the status given to us by the bootloader");
            return TERM_CMD_EXIT_SUCCESS;
        }
    }
    
    if(BL_result <= BOOTLOADER_EXIT_UPDATE_COMPLETE){
        ttprintf("BL_EXITCODE=%s\r\n", BL_BOOTCODES[BL_result]);
    }else{
        ttprintf("BL_EXITCODE=%d (invalid)\r\n", BL_result);
    }
    
    return TERM_CMD_EXIT_SUCCESS;
}

uint8_t CMD_verify(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("verifies a pic boot file\r\nUsage:\r\n\tverify [filename]");
            return TERM_CMD_EXIT_SUCCESS;
        }else{
            
            //the name is relative to the terminal's working directory, as for cat and cd
            char * filePath = FS_newCWD(handle->cwdPath, args[currArg]);
            if(filePath == NULL) return TERM_CMD_EXIT_ERROR;
            
            FIL* file = f_open(filePath, FA_READ);
            if(file){
                unsigned res = BL_verifyFile(file, handle);
                ttprintf("\"%s\" is %s\r\n", filePath, res ? "valid" : "invalid");
                f_close(file);
            }else{
                ttprintf("\"%s\" could not be found\r\n", filePath);
            }
            vPortFree(filePath);
        }
    }
    
    return TERM_CMD_EXIT_SUCCESS;
}

unsigned BL_verifyFile(FIL * file, TERMINAL_HANDLE * handle){
    unsigned ret = 1;
    unsigned endRecordFound = 0;
    char * buff = pvPortMalloc(BL_LINE_BUFFER_SIZE);
    THexFileInfo * fileInfo = pvPortMalloc(sizeof(THexFileInfo));
    if(buff == NULL || fileInfo == NULL){
        vPortFree(buff);
        vPortFree(fileInfo);
        return 0;
    }
    memset(fileInfo, 0, sizeof(THexFileInfo));
    
    uint32_t fileLength = f_size(file);
    if(fileLength == 0) fileLength = 1;    //avoid the division by zero
    uint32_t totalRead = 0;
    uint8_t perc = 0;
    uint8_t percTenth;
    uint8_t lastPerc = 0;
    TERM_sendVT100Code(handle, _VT100_CURSOR_DISABLE, 0);
    
    while(f_gets(buff, BL_LINE_BUFFER_SIZE, file) != 0){
        THexResult_t res = THEX_parseString(fileInfo, buff, 0, 0);
        if(res == THEX_EOF){
            endRecordFound = 1;
            break;
        }
        
        totalRead += strlen(buff);
        perc = (totalRead * 100) / fileLength;
        if(perc != lastPerc){
            lastPerc = perc;
            percTenth = perc / 10;
            ttprintf("scanning <%s%.*s%s%.*s%s> (%d%%)\r", TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_GREEN), percTenth, SYS_fullBar, TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_RED), 10-percTenth, SYS_emptyBar, TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_WHITE), perc);
        }
        
        if(res != THEX_OK && res < 0x1000){ 
            ret = 0;
        }
    }
    
    TERM_sendVT100Code(handle, _VT100_CURSOR_ENABLE, 0);
    TERM_sendVT100Code(handle, _VT100_ERASE_LINE, 0);
    
    vPortFree(buff);
    vPortFree(fileInfo);
    
    //a file without the end record is not complete (an upload that was cut off between two lines)
    return ret && endRecordFound;
}
