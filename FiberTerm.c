/*
 * The Fibernet's own terminal (TTerm). There is one terminal with two ways to it: through the UD3 ("debug fn" there)
 * and directly from the PC over UDP. Input arrives as MIN debug frames from either side (FIBER_termFeed), output
 * goes back as MIN debug frames (SERIAL_termPrint). Commands run inline in the terminal task.
 */
#include <xc.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#include "stream_buffer.h"
#include "semphr.h"
#include "TTerm.h"
#include "FiberTerm.h"
#include "SerialLink.h"
#include "AppConfig.h"
#include "version_info.h"

//the UART terminal; also used by libraries for debug output (TTerm_config.h)
TERMINAL_HANDLE * TERM_handle = NULL;

//input that hasn't been processed yet
static StreamBufferHandle_t streamRx;
//A stream buffer may only have one writer at a time, and keys come from two tasks (the serial receive task for
//the UD3's side, the UDP data task for the PC's side): whoever writes holds this
static SemaphoreHandle_t streamRxWriteMutex;
//how long a writer waits for the other one
#define FIBER_TERM_FEED_LOCK_TICKS 10

static void FIBER_termTask(void *pvParameters);

void FIBER_termInit(void){
    streamRx = xStreamBufferCreate(COMMS_TERM_STREAM_SIZE,1);
    streamRxWriteMutex = xSemaphoreCreateMutex();
    configASSERT(streamRx != NULL && streamRxWriteMutex != NULL);
    TERM_handle = TERM_createNewHandle(SERIAL_termPrint, 0, 1, &TERM_defaultList, 0, "root");
    
    xTaskCreate(FIBER_termTask, APP_TASK_TERM_NAME, APP_TASK_TERM_STACK, TERM_handle, APP_TASK_TERM_PRIO, NULL);
}

void FIBER_termFeed(const uint8_t * data, uint16_t length){
    //an empty frame has no keys; FreeRTOS asserts on a write of 0 bytes (prvWriteBytesToBuffer, debug builds)
    if(data == NULL || length == 0) return;
    //keys of the two sides end up in the order their frames arrive (a frame is never split by the other side's)
    if(!xSemaphoreTake(streamRxWriteMutex, FIBER_TERM_FEED_LOCK_TICKS)) return;
    xStreamBufferSend(streamRx, data, length, 2);
    xSemaphoreGive(streamRxWriteMutex);
}

static void FIBER_termTask(void *pvParameters){
    TERMINAL_HANDLE * termPtr = pvParameters;
    uint8_t c;
    while(1){
        xStreamBufferReceive(streamRx, &c,sizeof(c), portMAX_DELAY);
        TERM_processBuffer(&c, sizeof(c), termPtr);
    }
}

//Commands run inline in FIBER_termTask (TERM_startTaskPerCommand is off), so while one runs nothing else reads
//streamRx: an interactive command (top, iotop, tte) reads its keys here. Escape sequences are decoded into
//TTerm's key codes (_VT100_CURSOR_UP etc.), as TTerm does for its own input. Returns 0 after the timeout.
//Other terminals (the FTP server) have no key input: they get CTRL_C at once, so a live view draws once and ends.
static int16_t FIBER_termGetByte(TickType_t timeout){
    uint8_t c;
    return xStreamBufferReceive(streamRx, &c, 1, timeout) == 1 ? c : -1;
}

uint16_t FIBER_termGetKey(TERMINAL_HANDLE * handle, TickType_t timeout){
    if(handle != TERM_handle) return CTRL_C;
    int16_t c = FIBER_termGetByte(timeout);
    if(c < 0) return 0;
    if(c != 0x1b) return c;

    //the rest of a sequence follows right away; a lone ESC is returned as such
    c = FIBER_termGetByte(pdMS_TO_TICKS(20));
    if(c < 0) return 0x1b;
    if(c == 'O'){
        c = FIBER_termGetByte(pdMS_TO_TICKS(20));
        if(c == 'H') return _VT100_KEY_POS1;
        if(c == 'F') return _VT100_KEY_END;
        return _VT100_INVALID;
    }
    if(c != '[') return _VT100_INVALID;

    uint8_t num = 0;
    uint8_t len = 0;
    while(len++ < 8){
        c = FIBER_termGetByte(pdMS_TO_TICKS(20));
        if(c < 0) return _VT100_INVALID;
        if(c >= '0' && c <= '9'){
            if(num == 0) num = c;
            continue;
        }
        if(c == ';') continue;
        switch(c){
            case 'A': return _VT100_CURSOR_UP;
            case 'B': return _VT100_CURSOR_DOWN;
            case 'C': return _VT100_CURSOR_FORWARD;
            case 'D': return _VT100_CURSOR_BACK;
            case 'H': return _VT100_KEY_POS1;
            case 'F': return _VT100_KEY_END;
            case 'Z': return _VT100_BACKWARDS_TAB;
            case '~':
                switch(num){
                    case '1': case '7': return _VT100_KEY_POS1;
                    case '2': return _VT100_KEY_INS;
                    case '3': return _VT100_KEY_DEL;
                    case '4': case '8': return _VT100_KEY_END;
                    case '5': return _VT100_KEY_PAGE_UP;
                    case '6': return _VT100_KEY_PAGE_DOWN;
                }
                return _VT100_INVALID;
            default:
                return _VT100_INVALID;
        }
    }
    return _VT100_INVALID;
}

//The start screen: "Fibernet" with the colours of light running along a fibre (blue to cyan to white to pink, xterm
//256 colour codes), and the fibre with a light pulse below it. Plain ASCII: Teslaterm reads the terminal's text one
//byte per character. 43 columns wide plus the indent.
static const char * const FIBER_banner[] = {
    "      \x1b" "[38;5;33m____\x1b" "[38;5;39m___ \x1b" "[38;5;45m__                          \x1b" "[38;5;213m__\x1b" "[0m",
    "     \x1b" "[38;5;27m/ \x1b" "[38;5;33m___\x1b" "[38;5;39m_(_\x1b" "[38;5;45m) /_  \x1b" "[38;5;51m_\x1b" "[38;5;87m__  \x1b" "[38;5;123m____\x1b" "[38;5;159m___\x1b" "[38;5;195m__  \x1b" "[38;5;225m___  \x1b" "[38;5;219m/ \x1b" "[38;5;213m/_\x1b" "[0m",
    "    \x1b" "[38;5;27m/ \x1b" "[38;5;33m/_  \x1b" "[38;5;39m/ / \x1b" "[38;5;45m__ \x1b" "[38;5;51m\\/ \x1b" "[38;5;87m_ \\/ \x1b" "[38;5;123m___\x1b" "[38;5;159m/ _\x1b" "[38;5;195m_ \\/ \x1b" "[38;5;225m_ \x1b" "[38;5;219m\\/ _\x1b" "[38;5;213m_/\x1b" "[0m",
    "   \x1b" "[38;5;27m/ _\x1b" "[38;5;33m_/ / \x1b" "[38;5;39m/ \x1b" "[38;5;45m/_/ \x1b" "[38;5;51m/  \x1b" "[38;5;87m__/ \x1b" "[38;5;123m/  / \x1b" "[38;5;159m/ \x1b" "[38;5;195m/ /  \x1b" "[38;5;225m__\x1b" "[38;5;219m/ /_\x1b" "[0m",
    "  \x1b" "[38;5;27m/_/   \x1b" "[38;5;33m/_\x1b" "[38;5;39m/_.\x1b" "[38;5;45m___/\x1b" "[38;5;51m\\__\x1b" "[38;5;87m_/_/  \x1b" "[38;5;123m/_\x1b" "[38;5;159m/ /\x1b" "[38;5;195m_/\\_\x1b" "[38;5;225m__/\x1b" "[38;5;219m\\__/\x1b" "[0m",
    "  \x1b" "[38;5;17m--\x1b" "[38;5;18m---\x1b" "[38;5;19m----\x1b" "[38;5;20m-----\x1b" "[38;5;27m------\x1b" "[38;5;33m=======\x1b" "[38;5;45m========\x1b" "[38;5;87m=====\x1b" "[38;5;159m===\x1b" "[1;97m>*\x1b" "[0m",
};

//TERM_startupText (TTerm_config.h): the banner is longer than one print call may be, so it is printed line by line
const char * FIBER_printBanner(void * handlePtr){
    TERMINAL_HANDLE * handle = (TERMINAL_HANDLE *) handlePtr;
    uint32_t line;
    for(line = 0; line < sizeof(FIBER_banner) / sizeof(FIBER_banner[0]); line++){
        ttprintfEcho("%s\r\n", FIBER_banner[line]);
    }
    //what this firmware is (version_info.h), as the "version" command says it
    ttprintfEcho("  Fibernet firmware %s\r\n", FIBERNET_FW_DESCRIPTION);
    return "";
}
