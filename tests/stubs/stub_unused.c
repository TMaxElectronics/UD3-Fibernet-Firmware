/*
 * Functions that linked firmware code refers to but no test calls. Defined without the real headers and parameters, so
 * a changed signature doesn't matter. If the linker misses another one after a change of the firmware, add it here.
 * Weak: a test that needs one defines it itself (test_boot.c: the bootloader connection).
 */
#include "test.h"

#define UNUSED(NAME) __attribute__((weak)) void NAME(void){ FAIL(#NAME "() is not part of the tests"); }

//FS_task: SD card driver
UNUSED(SPI_init)
UNUSED(disk_setSPIHandle)
UNUSED(disk_initialize)
UNUSED(disk_uninitialize)
UNUSED(xTaskGetCurrentTaskHandle)
UNUSED(f_mount)
UNUSED(f_chdir)
UNUSED(f_rename)

//communication_api.c: the UART end of the bootloader connection
UNUSED(OpenConnection)
UNUSED(CloseConnection)
UNUSED(ReadData)
UNUSED(WriteData)

//top, iotop and the editor tte only draw on the terminal
__attribute__((weak)) int REGISTER_apps(void * list){ return 0xff; }
__attribute__((weak)) int iotop_stat_ptr(void * stats){ return 0; }
