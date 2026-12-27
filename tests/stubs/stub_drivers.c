#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <xc.h>
#include "test.h"
#include "FreeRTOS.h"
#include "SerialLink.h"
#include "Timer.h"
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

static unsigned rawMode = 0;
void (*uart_onRawWrite)(const uint8_t * data, uint32_t length, unsigned freeAfterSend) = NULL;
uint32_t (*uart_onRawRead)(uint8_t * dst, uint32_t length) = NULL;

void (*uart_onText)(const char * text, uint32_t length) = NULL;
void uart_clearText(void){ textLength = 0; uart_text[0] = 0; }
void uart_setRawMode(unsigned on){ rawMode = on; }

void SERIAL_init(uint32_t baud, volatile uint32_t * txPin, uint8_t rxPin){}
void SERIAL_setBaud(uint32_t baud){ uart_baud = baud; }

//entering and leaving raw mode throw away what was received: counted as flushes
void SERIAL_enterRawMode(){ rawMode = 1; uart_flushes++; }
void SERIAL_leaveRawMode(){ rawMode = 0; uart_flushes++; }
unsigned SERIAL_isRawMode(){ return rawMode; }

uint32_t SERIAL_rawRead(uint8_t * dst, uint32_t length){
    if(!rawMode) FAIL("SERIAL_rawRead() outside of raw mode");
    return uart_onRawRead ? uart_onRawRead(dst, length) : 0;
}

SerialStats_t uart_stats;
uint32_t uart_rxDmaPriority = 3;
const SerialStats_t * SERIAL_getStats(void){ return &uart_stats; }
uint32_t SERIAL_getRxDmaPriority(void){ return uart_rxDmaPriority; }
void SERIAL_setRxDmaPriority(uint32_t priority){ uart_rxDmaPriority = priority; }

void SERIAL_queBuffer(uint8_t * data, uint32_t length, unsigned freeAfterSend){
    //the bootloader protocol goes to the test's simulation of the UD3's bootloader
    if(rawMode && uart_onRawWrite){
        uart_onRawWrite(data, length, freeAfterSend);
        if(freeAfterSend) vPortFree(data);
        return;
    }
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
    //the real functions hand the text on (to FiberComms.c): a test of that sets the hook
    if(uart_onText != NULL) uart_onText(&uart_text[textLength], length);
    textLength += length;
    return length;
}
#define PRINT() va_list arg; va_start(arg, format); uint32_t length = print(format, arg); va_end(arg); return length
uint32_t SERIAL_print(char * format, ...){ PRINT(); }
uint32_t SERIAL_printDebug(char * format, ...){ PRINT(); }
uint32_t SERIAL_termPrint(void * port, char * format, ...){ PRINT(); }

//------------------------------------------------------------------------------------------------------ LAN9250 and LEDs
unsigned eth_linkUp = 1;
unsigned led_ethPackets = 0, led_minPackets = 0;
int led_waitingForID = -1;

unsigned ETH_CheckLinkUp(){ return eth_linkUp; }
EthStats_t eth_stats;
const EthStats_t * ETH_getStats(void){ return &eth_stats; }

//the SD card driver's side of linkstat. Weak: test_sd.c links the real driver
#include "diskio.h"
SdDiag_t sd_diag;
unsigned sd_hasDiag = 1;
__attribute__((weak)) DRESULT disk_ioctl(BYTE drive, BYTE control, void * buffer){
    if(control != SD_DIAG_IOCTL || !sd_hasDiag) return RES_PARERR;
    *(SdDiag_t *) buffer = sd_diag;
    return RES_OK;
}
__attribute__((weak)) DSTATUS disk_status(BYTE drive){ return sd_diag.notInitialised ? STA_NOINIT : 0; }

void LED_init(){}
void LED_ethPacketReceivedHook(){ led_ethPackets++; }
void LED_minPacketReceivedHook(){ led_minPackets++; }
void LED_setWaitingForID(unsigned waiting){ led_waitingForID = waiting; }

//--------------------------------------------------------------------------------------------------------- other hardware
//the run time counter of "top": timer 2/3 through Modules/Pic32Timer
unsigned timer_number = 0, timer_32Bit = 0, timer_prescaler = 0, timer_enabled = 0;
//(the handle type is TimerHandle_t in the library as committed and TmrHandle_t in a fixed one: taken from the prototype)
typedef __typeof__(Tmr_init(0, 0)) STUB_TimerHandlePtr_t;
STUB_TimerHandlePtr_t Tmr_init(uint32_t timerNumber, uint32_t enable32BitMode){
    timer_number = timerNumber; timer_32Bit = enable32BitMode;
    return (STUB_TimerHandlePtr_t) &timer_number;
}
void TMR_setPrescaler(STUB_TimerHandlePtr_t handle, uint32_t scaler){ timer_prescaler = scaler; }
void TMR_setEnabled(STUB_TimerHandlePtr_t handle, uint32_t enabled){ timer_enabled = enabled; }

void vHardwareConfigurePerformance(void){}
void vHardwareUseMultiVectoredInterrupts(void){}
void __pic32_software_reset(void){ FAIL("reset"); }
