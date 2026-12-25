/*
 * The drivers' functions the tested files call: UART, LAN9250, LED. This is the only place (besides test_boot.c, see
 * there) that depends on the drivers' signatures; it includes their headers, so a changed signature is a compile error here.
 */
#ifndef STUB_DRIVERS_H
#define STUB_DRIVERS_H

#include <stdint.h>
#include <stddef.h>

//---- UART: the data queued with UART_queBuffer(), one entry per call. Buffers to be freed are freed right away
typedef struct{ size_t length; unsigned freeAfterSend; uint8_t data[600]; } UartBuffer;
extern UartBuffer uart_queued[64];
extern unsigned uart_queuedCount;
extern uint32_t uart_baud;                  //last UART_setBaud(), 0 if it wasn't called
extern unsigned uart_flushes;

extern char uart_text[65536];               //everything printed with UART_print(), UART_printDebug() and UART_termPrint()
void uart_clearText(void);

//---- LAN9250 and LEDs
extern unsigned eth_linkUp;
extern unsigned led_ethPackets, led_minPackets;
extern int led_waitingForID;

#endif
