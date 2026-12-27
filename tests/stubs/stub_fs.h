/*
 * The SD card for the host tests: FatFs' functions (the real ff.h) on files in memory. Models the firmware's FatFs:
 * f_open() returns an allocated FIL or NULL, names ignore case, f_gets() keeps CR and needs 4 bytes more than it returns.
 */
#ifndef STUB_FS_H
#define STUB_FS_H

#include "FreeRTOS.h"
#include "ff.h"

void fs_addFile(const char * path, const void * data, size_t length);
void fs_addText(const char * path, const char * text);
void fs_addDir(const char * path);
void fs_setAttributes(const char * path, BYTE attributes);
unsigned fs_exists(const char * path);
const char * fs_content(const char * path);     //NUL terminated, fails the test if the file doesn't exist
size_t fs_size(const char * path);
unsigned fs_openFiles(void);                    //files and directories still open

extern size_t fs_freeSpace;                     //bytes that can still be written
extern FRESULT fs_readResult, fs_writeResult;   //returned by every f_read / f_write if not FR_OK
extern FRESULT fs_openResult;                   //every f_open fails with this if not FR_OK

#endif
