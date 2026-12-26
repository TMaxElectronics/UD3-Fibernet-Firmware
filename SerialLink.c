/*
 * The serial link to the UD3 (UART 2), on top of the Pic32Uart and Pic32DMA libraries. See SerialLink.h
 */

#include <stdio.h>
#include <xc.h>
#include <string.h>
#include <stdarg.h>

#include "FreeRTOSConfig.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "UART.h"
#include "UARTconfig.h"
#include "DMAutils.h"
#include "SerialLink.h"
#include "LED.h"
#include "FiberComms.h"
#include "min.h"
#include "min_id.h"

//the UART module the UD3 is connected to and the PPS output code of its TX pin
#define SERIAL_UART_MODULE 2
#define SERIAL_PPS_U2TX 0b0010

//how long a buffer may wait for the transmitter to become free
#define SERIAL_SEND_TIMEOUT pdMS_TO_TICKS(1000)

//received bytes are handed to MIN in chunks of this size
#define SERIAL_RX_CHUNK_SIZE 32

//Priorities of the two DMA channels of the UART (3 is the highest). Receiving comes first: a byte that is not
//taken out of the UART in time is lost, a byte that is sent a little later is not. This is the order the firmware
//had before it used the libraries (receive above transmit); the library's own order is receive 1, transmit 2
#define SERIAL_RX_DMA_PRIORITY 3
#define SERIAL_TX_DMA_PRIORITY 0

//longest text a single print call can produce, longer output is cut off
#define SERIAL_PRINT_BUFFER_SIZE 512

typedef struct{
    uint16_t dataLength;
    unsigned freeAfterSend;
    uint8_t * data;
} SerialSendQueueElement_t;

static volatile unsigned SERIAL_rawMode = 0;
//what the receive task has seen of SERIAL_rawMode: once this is set it doesn't touch the receive buffer any more
static volatile unsigned SERIAL_rawModeSeen = 0;
//how long SERIAL_enterRawMode waits for that (the receive task runs every tick)
#define SERIAL_RAW_MODE_WAIT pdMS_TO_TICKS(20)

static UartHandle_t * SERIAL_uart;
static QueueHandle_t SERIAL_sendQueue;
static SerialStats_t SERIAL_stats;

static void SERIAL_sendTask(void *pvParameters);
static void SERIAL_receiveTask(void *pvParameters);

void SERIAL_init(uint32_t baud, volatile uint32_t* TXPinReg, uint8_t RXPinReg){
    //8 data bits, no parity, no flow control. The library switches the module on, receiver and transmitter stay off
    SERIAL_uart = UART_init(SERIAL_UART_MODULE, baud);
    configASSERT(SERIAL_uart != NULL);

    //the library doesn't initialise these fields of its handle (its memory is not zeroed), and whatever is in them
    //would be written into the interrupt enable bits of the UART
    SERIAL_uart->internalIrqs = 0;
    SERIAL_uart->externalIrqs = 0;
    UART_setIRQsEnabled(SERIAL_uart, 0);

    //The UART's own interrupt vector stays at priority 0, so it never fires: overrun and framing errors are polled
    //in the receive task as before. (The library enables the error interrupt for its receive ring buffer.)
    UART_setInterruptPriority(SERIAL_uart, 0, 0);

    //set PPS to the selected pins
    U2RXR = RXPinReg;
    *TXPinReg = SERIAL_PPS_U2TX;

    //receive: a DMA channel writes every received byte into a ring buffer (UART_BUFFERSIZE)
    //transmit: a DMA channel feeds the UART from the buffer given to UART_sendBuffer
    UART_setInternalRWEnabled(SERIAL_uart, 1, 1);
    configASSERT(UART_isRxDMAEnabled(SERIAL_uart) && UART_isTxDMAEnabled(SERIAL_uart));

    //don't restart the receive channel by itself after a DMA error (the library leaves this uninitialised)
    SERIAL_uart->rxDMAHandle->restartOnError = 0;

    //The receive channel runs without interrupts, as it did before the libraries. The library switches on the
    //abort and the address error interrupt, and its handler then sets the read position of the ring buffer to 0
    //without the channel's write position following. The two flags are polled in the receive task and counted
    DMA_setIRQEnabled(SERIAL_uart->rxDMAHandle->channelHandle, 0);
    DMA_setInterruptConfig(SERIAL_uart->rxDMAHandle->channelHandle, -1, -1, -1, -1, -1, -1, 0, 0);

    SERIAL_setRxDmaPriority(SERIAL_RX_DMA_PRIORITY);
    DMA_setChannelAttributes(SERIAL_uart->txDMAHandle, -1, -1, -1, -1, SERIAL_TX_DMA_PRIORITY);

    //The library also allocates a buffer of UART_BUFFERSIZE for its UART_printf, which is not used here (text
    //goes out in MIN frames). RAM is tight, so give it back. UART_printf must not be called on this handle.
    UART_FREE(SERIAL_uart->txBuffer);
    SERIAL_uart->txBuffer = NULL;

    //contains pointers to the buffers to be sent
    SERIAL_sendQueue = xQueueCreate(SERIAL_SENDQUEUE_LENGTH, sizeof(SerialSendQueueElement_t*));

    //Serial Send / Receive Tasks
    xTaskCreate(SERIAL_sendTask, APP_TASK_SERIAL_SEND_NAME, APP_TASK_SERIAL_SEND_STACK, NULL, APP_TASK_SERIAL_SEND_PRIO, NULL);
    xTaskCreate(SERIAL_receiveTask, APP_TASK_SERIAL_RECV_NAME, APP_TASK_SERIAL_RECV_STACK, NULL, APP_TASK_SERIAL_RECV_PRIO, NULL);

    //switch on receiver and transmitter (the receive DMA has to run before this point to avoid an overflow in the
    //time that we initialize other stuff)
    UART_setTxEnabled(SERIAL_uart, 1);
    UART_setRxEnabled(SERIAL_uart, 1);
}

static void SERIAL_sendTask(void *pvParameters){
    SerialSendQueueElement_t * toSendData;
    while(1){
        //get the pointer to the element to be sent
        if(xQueueReceive(SERIAL_sendQueue, &toSendData, 1000)){
            //if this is NULL, then something went wrong, discard this buffer position
            if(toSendData != NULL){
                if(toSendData->dataLength > 0){
                    //blocks until the DMA has moved the whole buffer into the UART
                    SERIAL_stats.txBuffers++;
                    if(UART_sendBuffer(SERIAL_uart, (char *) toSendData->data, toSendData->dataLength, SERIAL_SEND_TIMEOUT, 0) != toSendData->dataLength){
                        SERIAL_stats.txTimeouts++;
                        SERIAL_sendStringImmediate("\r\nUART TX DMA timeout!\r\n", 1);
                    }
                }

                //if the buffer we were transmitting expects to be freed do so
                if(toSendData->freeAfterSend && toSendData->data != NULL) vPortFree(toSendData->data);

                //free the queue element itself
                vPortFree(toSendData);
            }
        }
    }
}

//Overrun and framing errors of the receiver and errors of its DMA channel: counted for the "linkstat" command
static void SERIAL_checkReceiveErrors(void){
    //The error interrupt flag of the UART stays set until it is cleared here (the interrupt itself never fires,
    //its priority is 0). The FERR bit alone can't be polled: it belongs to the byte at the head of the receive
    //FIFO, and the DMA has taken that byte away long before this task looks
    unsigned errorFlag = (SERIAL_uart->descriptor->ifsReg->w & SERIAL_uart->descriptor->errorMask) != 0;

    if(UART_isOERR(SERIAL_uart)){
        //An overrun: the receive FIFO (8 bytes) was full, so the DMA didn't take the bytes out in time. Bytes
        //are lost, MIN has to deal with that. Clearing the bit empties the FIFO and lets the receiver go on
        SERIAL_stats.rxOverruns++;
        UART_clearOERR(SERIAL_uart);
        LED_errorFlashHook();
    }else if(errorFlag || UART_isFERR(SERIAL_uart)){
        //a framing error (no stop bit): noise on the line or a wrong baud rate
        SERIAL_stats.rxFramingErrors++;
        UART_clearFERR(SERIAL_uart);
        LED_errorFlashHook();
    }
    if(errorFlag) UART_clearErrorIF(SERIAL_uart);

    //transfer aborted or address error of the receive channel. Neither should ever happen
    DmaHandle_t * channel = SERIAL_uart->rxDMAHandle->channelHandle;
    uint32_t dmaFlags = channel->INT->w & (_DCH0INT_CHTAIF_MASK | _DCH0INT_CHERIF_MASK);
    if(dmaFlags){
        SERIAL_stats.rxDmaErrors++;
        *(channel->INTCLR) = dmaFlags;
        LED_errorFlashHook();
    }
}

static void SERIAL_receiveTask(void *pvParameters){
    uint8_t chunk[SERIAL_RX_CHUNK_SIZE];

    while(1){
        //hand everything the DMA has received since the last pass to MIN (unless the bootloader reads the link)
        unsigned firstChunk = 1;
        while(!(SERIAL_rawModeSeen = SERIAL_rawMode)){
            //First see how much there is, then read no more than that. DMA_RB_read alone reads up to the DMA's
            //write position as it is at that very moment, a few instructions before it loads the byte. This way
            //every byte has been in the buffer for the time of a function call before it is read
            uint32_t pending = DMA_RB_available(SERIAL_uart->rxDMAHandle);
            if(pending == 0) break;
            if(firstChunk){
                firstChunk = 0;
                //(a wrong value is possible when the DMA wraps around between the two reads in DMA_RB_available)
                if(pending <= UART_BUFFERSIZE && pending > SERIAL_stats.rxMaxPending) SERIAL_stats.rxMaxPending = pending;
            }
            if(pending > sizeof(chunk)) pending = sizeof(chunk);

            uint32_t count = DMA_RB_read(SERIAL_uart->rxDMAHandle, chunk, pending);
            if(count == 0) break;
            SERIAL_stats.rxBytes += count;
            min_poll(COMMS_UART, chunk, count);
        }

        SERIAL_checkReceiveErrors();
        vTaskDelay(1);
    }
}

const SerialStats_t * SERIAL_getStats(void){
    return &SERIAL_stats;
}

uint32_t SERIAL_getRxDmaPriority(void){
    return SERIAL_uart->rxDMAHandle->channelHandle->CON->CHPRI;
}

void SERIAL_setRxDmaPriority(uint32_t priority){
    if(priority > 3) return;
    DMA_setChannelAttributes(SERIAL_uart->rxDMAHandle->channelHandle, -1, -1, -1, -1, priority);
}

//throws away everything received so far
static void SERIAL_flush(){
    uint8_t trash[SERIAL_RX_CHUNK_SIZE];
    while(DMA_RB_read(SERIAL_uart->rxDMAHandle, trash, sizeof(trash)) != 0);
}

void SERIAL_enterRawMode(){
    SERIAL_rawMode = 1;
    
    //The receive task may be between its check of the flag and its read of the receive buffer. Wait until it has
    //seen the flag: the ring buffer has one read position, two tasks reading at once would lose or repeat bytes
    TickType_t start = xTaskGetTickCount();
    while(!SERIAL_rawModeSeen && (xTaskGetTickCount() - start) < SERIAL_RAW_MODE_WAIT) vTaskDelay(1);
    
    SERIAL_flush();
}

void SERIAL_leaveRawMode(){
    SERIAL_flush();
    SERIAL_rawMode = 0;
}

unsigned SERIAL_isRawMode(){
    return SERIAL_rawMode;
}

uint32_t SERIAL_rawRead(uint8_t * dst, uint32_t length){
    return DMA_RB_read(SERIAL_uart->rxDMAHandle, dst, length);
}

//sends a string directly to the output buffer, in case there is some dramatic error
//no semaphore is used here as this will only be called from a context where an error prevents it from being released (tx error, _general_exception_handler, vAssert, etc.)
void SERIAL_sendStringImmediate(char * data, unsigned newLine){
    UART_sendString(SERIAL_uart, data);
    if(newLine) UART_sendString(SERIAL_uart, "\r\n");
}

//format the text and send it to the debug min ID (to the UD3 and to the PC, see COMMS_sendDebugText)
static uint32_t SERIAL_vprintDebugFrames(const char * format, va_list arg){
    char * buff = pvPortMalloc(SERIAL_PRINT_BUFFER_SIZE);
    if(buff == NULL) return 0;

    int length = vsnprintf(buff, SERIAL_PRINT_BUFFER_SIZE, format, arg);
    if(length < 0) length = 0;
    if(length >= SERIAL_PRINT_BUFFER_SIZE) length = SERIAL_PRINT_BUFFER_SIZE - 1;

    COMMS_sendDebugText(buff, length);

    vPortFree(buff);
    return length;
}

uint32_t SERIAL_vprintDebug(const char * format, va_list arg){
#ifdef SERIAL_ALLOW_DEBUG
    return SERIAL_vprintDebugFrames(format, arg);
#else
    return 0;
#endif
}

uint32_t SERIAL_printDebug(char * format, ...){
    va_list arg;
    va_start (arg, format);
    uint32_t length = SERIAL_vprintDebug(format, arg);
    va_end (arg);
    return length;
}

uint32_t SERIAL_print(char * format, ...){
    va_list arg;
    va_start (arg, format);
    uint32_t length = SERIAL_vprintDebugFrames(format, arg);
    va_end (arg);
    return length;
}

uint32_t SERIAL_termPrint(void * port, char * format, ...){
    va_list arg;
    va_start (arg, format);
    uint32_t length = SERIAL_vprintDebugFrames(format, arg);
    va_end (arg);
    return length;
}

void SERIAL_queBuffer(uint8_t * data, uint32_t length, unsigned freeAfterSend){
    SerialSendQueueElement_t * toSendData = pvPortMalloc(sizeof(SerialSendQueueElement_t));
    if(toSendData == NULL){
        SERIAL_stats.txNoMemory++;
        if(freeAfterSend) vPortFree(data);
        return;
    }
    toSendData->dataLength = length;
    toSendData->data = data;
    toSendData->freeAfterSend = freeAfterSend;
    if(!xQueueSend(SERIAL_sendQueue, &toSendData, 10)){ //queue buffer to be sent out via UART. If we can't enqueue it we have to free it
        SERIAL_stats.txQueueFull++;
        if(freeAfterSend) vPortFree(toSendData->data);
        vPortFree(toSendData);
    }
}

uint32_t SERIAL_queEmpty(){
    return uxQueueMessagesWaiting(SERIAL_sendQueue) ? pdFALSE : pdTRUE;
}

void SERIAL_setBaud(uint32_t newBaud){
    if(newBaud == 0) return;
    UART_setBaud(SERIAL_uart, newBaud);
}

uint32_t SERIAL_getBaud(){
    return UART_getBaud(SERIAL_uart);
}
