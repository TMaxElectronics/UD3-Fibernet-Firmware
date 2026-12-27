/*
 * The drivers' functions the tested files call: UART (SerialLink), timer, LAN9250, LED. This is the only place (besides test_boot.c, see
 * there) that depends on the drivers' signatures; it includes their headers, so a changed signature is a compile error here.
 */
#ifndef STUB_DRIVERS_H
#define STUB_DRIVERS_H

#include <stdint.h>
#include <stddef.h>
#include "SerialLink.h"
#include "LAN9250.h"

//---- UART: the data queued with SERIAL_queBuffer(), one entry per call. Buffers to be freed are freed right away
typedef struct{ size_t length; unsigned freeAfterSend; uint8_t data[600]; } UartBuffer;
extern UartBuffer uart_queued[64];
extern unsigned uart_queuedCount;
extern uint32_t uart_baud;                  //last SERIAL_setBaud(), 0 if it wasn't called
extern unsigned uart_flushes;               //SERIAL_enterRawMode() and SERIAL_leaveRawMode() calls
void uart_setRawMode(unsigned on);          //as if the bootloader protocol was running
extern SerialStats_t uart_stats;            //what SERIAL_getStats() returns
extern uint32_t uart_rxDmaPriority;         //SERIAL_setRxDmaPriority() / SERIAL_getRxDmaPriority()
//the other end in raw mode (test_boot.c): buffers queued while raw mode is on go to uart_onRawWrite instead of
//uart_queued, SERIAL_rawRead() takes its bytes from uart_onRawRead (nothing if it is NULL)
extern void (*uart_onRawWrite)(const uint8_t * data, uint32_t length, unsigned freeAfterSend);
extern uint32_t (*uart_onRawRead)(uint8_t * dst, uint32_t length);

extern char uart_text[65536];               //everything printed with SERIAL_print(), SERIAL_printDebug() and SERIAL_termPrint()
void uart_clearText(void);
extern void (*uart_onText)(const char * text, uint32_t length);    //called with every text printed, if set

//---- LAN9250 and LEDs
extern unsigned eth_linkUp;
#include "FS.h"
extern SdDiag_t sd_diag;                                            //what the SD card driver's counters are
extern unsigned sd_hasDiag;                                         //0: a driver without counters
extern EthStats_t eth_stats;                                        //what ETH_getStats() returns
extern unsigned led_ethPackets, led_minPackets;
extern int led_waitingForID;

//---- run time counter: what startup() set up with Tmr_init(), TMR_setPrescaler() and TMR_setEnabled()
extern unsigned timer_number, timer_32Bit, timer_prescaler, timer_enabled;

#endif
