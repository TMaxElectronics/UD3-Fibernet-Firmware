/*
 * The serial link to the UD3 (UART 2). The UART itself is driven by the Pic32Uart library (Modules/Pic32Uart,
 * with Modules/Pic32DMA); this module adds what the Fibernet needs on top of it: the queue of buffers to send,
 * the task that feeds received bytes to MIN, the debug print through MIN frames and the raw access the UD3
 * bootloader protocol uses.
 */
#ifndef SERIALLINK_INC
#define SERIALLINK_INC

#include <stdint.h>
#include <stdarg.h>

//Allow SERIAL_printDebug to send its text to the UD3
//#define SERIAL_ALLOW_DEBUG

//sets up UART 2 with its pins, the receive ring buffer, the transmit DMA and the send and receive tasks
void SERIAL_init(uint32_t baud, volatile uint32_t* TXPinReg, uint8_t RXPinReg);

//queues a buffer for sending. With freeAfterSend the buffer is freed (vPortFree) once it is sent or dropped
void SERIAL_queBuffer(uint8_t * data, uint32_t length, unsigned freeAfterSend);
//pdTRUE if no buffer is waiting to be sent
uint32_t SERIAL_queEmpty();

//Raw mode, for the UD3's bootloader protocol: while it is on, received bytes are left for SERIAL_rawRead instead
//of being fed to MIN (and FiberComms.c doesn't forward data from the network). Entering and leaving throw away
//what has been received so far.
void SERIAL_enterRawMode();
void SERIAL_leaveRawMode();
unsigned SERIAL_isRawMode();
//takes up to length received bytes out of the receive buffer, returns how many there were (doesn't wait)
uint32_t SERIAL_rawRead(uint8_t * dst, uint32_t length);

//text to the UD3's debug MIN ID, split into as many frames as needed. At most SERIAL_PRINT_BUFFER_SIZE characters
uint32_t SERIAL_print(char * format, ...);
//same, as print function of the UART terminal (TTerm); the port is unused
uint32_t SERIAL_termPrint(void * port, char * format, ...);
//same, but only if SERIAL_ALLOW_DEBUG is defined
uint32_t SERIAL_printDebug(char * format, ...);
//same, for functions that take their own variable arguments
uint32_t SERIAL_vprintDebug(const char * format, va_list arg);

//writes a string straight into the UART (busy waiting, no RTOS calls), for error handlers
void SERIAL_sendStringImmediate(char * data, unsigned newLine);

void SERIAL_setBaud(uint32_t newBaud);
uint32_t SERIAL_getBaud();

//Counters since the start, for the "linkstat" command. Written by the send and receive tasks without a lock
typedef struct{
    uint32_t rxBytes;           //bytes taken out of the receive buffer and handed to MIN
    uint32_t rxOverruns;        //the UART's receive FIFO ran over: bytes were lost
    uint32_t rxFramingErrors;   //bytes without a stop bit
    uint32_t rxDmaErrors;       //abort or address error of the receive DMA channel
    uint32_t rxMaxPending;      //most bytes found waiting in the receive buffer (its size is UART_BUFFERSIZE: more are lost)
    uint32_t txBuffers;         //buffers handed to the transmitter
    uint32_t txTimeouts;        //of these: not sent within the time limit
    uint32_t txQueueFull;       //buffers dropped because the send queue was full
    uint32_t txNoMemory;        //buffers dropped because there was no memory for the queue element
} SerialStats_t;
const SerialStats_t * SERIAL_getStats(void);

//Priority of the receive DMA channel (0 to 3, 3 is the highest). Can be changed while the link runs, to compare
uint32_t SERIAL_getRxDmaPriority(void);
void SERIAL_setRxDmaPriority(uint32_t priority);

#endif
