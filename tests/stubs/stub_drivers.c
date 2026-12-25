#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <xc.h>
#include "test.h"
#include "FreeRTOS.h"
#include "UART.h"
#include "LAN9250.h"
#include "LED.h"
#include "ConfigPerformance.h"
#include "stub_drivers.h"

#define DEFINE_REGISTER(NAME) volatile uint32_t NAME;
STUB_REGISTERS(DEFINE_REGISTER)
volatile typeof(PORTAbits) PORTAbits;

//---------------------------------------------------------------------------------------------------------------- UART
UartBuffer uart_queued[64];
unsigned uart_queuedCount = 0;
uint32_t uart_baud = 0;
unsigned uart_flushes = 0;
char uart_text[65536];
static size_t textLength = 0;

volatile uint8_t UART_bootloader = pdFALSE;

void uart_clearText(void){ textLength = 0; uart_text[0] = 0; }

void UART_init(uint32_t baud, volatile uint32_t * txPin, uint8_t rxPin){}
void UART_setBaud(uint64_t baud){ uart_baud = baud; }
void UART_flush(){ uart_flushes++; }

void UART_queBuffer(uint8_t * data, uint32_t length, unsigned freeAfterSend){
    if(uart_queuedCount == 64) FAIL("too much data for the UART");
    UartBuffer * buffer = &uart_queued[uart_queuedCount++];
    if(length > sizeof(buffer->data)) FAIL("UART buffer of %u bytes", length);
    memcpy(buffer->data, data, length);
    buffer->length = length;
    buffer->freeAfterSend = freeAfterSend;
    if(freeAfterSend) vPortFree(data);
}

static uint32_t print(const char * format, va_list arg){
    int length = vsnprintf(&uart_text[textLength], sizeof(uart_text) - textLength, format, arg);
    if(length < 0 || textLength + length >= sizeof(uart_text)) FAIL("too much text printed");
    textLength += length;
    return length;
}
#define PRINT() va_list arg; va_start(arg, format); uint32_t length = print(format, arg); va_end(arg); return length
uint32_t UART_print(char * format, ...){ PRINT(); }
uint32_t UART_printDebug(char * format, ...){ PRINT(); }
uint32_t UART_termPrint(void * port, char * format, ...){ PRINT(); }

//------------------------------------------------------------------------------------------------------ LAN9250 and LEDs
unsigned eth_linkUp = 1;
unsigned led_ethPackets = 0, led_minPackets = 0;
int led_waitingForID = -1;

unsigned ETH_CheckLinkUp(){ return eth_linkUp; }
void LED_init(){}
void LED_ethPacketReceivedHook(){ led_ethPackets++; }
void LED_minPacketReceivedHook(){ led_minPackets++; }
void LED_setWaitingForID(unsigned waiting){ led_waitingForID = waiting; }

//--------------------------------------------------------------------------------------------------------- other hardware
void vHardwareConfigurePerformance(void){}
void vHardwareUseMultiVectoredInterrupts(void){}
void __pic32_software_reset(void){ FAIL("reset"); }
