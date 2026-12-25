/*
 * File:   LED.c
 * Author: Thorb
 *
 * Created on October 19, 2020, 9:20 PM
 */


#include <xc.h>
#include <stdint.h>

#include "FreeRTOSConfig.h"
#include "FreeRTOS.h"
#include "LED.h"
#include "task.h"
#include "System.h"
#include "AppConfig.h"
#include "Board.h"

//in LED task cycles (5 ms)
#define LED_BLINK_TIME 10
#define LED_WAITING_BLINK_TIME 20

static int32_t minLEDTime = 0;
static int32_t ethLEDTime = 0;
static int32_t errLEDTime = 0;
static volatile unsigned ethError = 1;
static volatile unsigned ethReady = 0;
static volatile unsigned waitingForID = 0;

const uint8_t LED_generalExceptionCode[] = {1,1,0,0xfe,0,0xff};
const uint8_t LED_stackOverflowCode[] = {0,0,0,0xfe,1,1,1,0xff};
const uint8_t LED_mallocFailedCode[] = {1,1,0xfe,0,0,1,0,0xff};
const uint8_t LED_assertCode[] = {0, 1, 0xfe, 0, 0, 0, 0xfe, 0, 0, 0, 0xff};

void LED_init(){
    //the LED pins are set up (open drain outputs, all off) by BOARD_init
    xTaskCreate(LED_task, APP_TASK_LED_NAME, APP_TASK_LED_STACK, NULL, APP_TASK_LED_PRIO, NULL);
}

//green LED: on once we have an IP address, blinks on received ethernet packets
static void LED_updateEthLED(){
    if(--ethLEDTime < 0){
        ethLEDTime = 0;
        if(ethReady){
            BOARD_LED_ETH_ON();
        }else{
            BOARD_LED_ETH_OFF();
        }
    }
}

//Handle led IO
void LED_task(void * params){
    uint32_t waitingBlinkCount = 0;
    while(1){

        if(--minLEDTime < 0){
            minLEDTime = 0;
            BOARD_LED_MIN_OFF();
        }
        
        if(waitingForID){
            //still waiting for the UD3's ID: blink the error LED (takes priority over the other error states)
            if(++waitingBlinkCount >= LED_WAITING_BLINK_TIME){
                waitingBlinkCount = 0;
                BOARD_LED_ERR_TOGGLE();
            }
            if(ethError){
                BOARD_LED_ETH_OFF();
            }else{
                LED_updateEthLED();
            }
        }else if(ethError){
            BOARD_LED_ETH_OFF();
            
            BOARD_LED_ERR_ON();
        }else{
            LED_updateEthLED();

            if(--errLEDTime < 0){
                errLEDTime = 0;
                BOARD_LED_ERR_OFF();
            }else{
                BOARD_LED_MIN_OFF();
                BOARD_LED_ETH_OFF();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void LED_ethLinkStateChangeHook(unsigned newState){
    ethError = !newState;
}

void LED_ethDHCPStateChangeHook(unsigned newState){
    ethReady = newState;
}

void LED_setWaitingForID(unsigned waiting){
    waitingForID = waiting;
    //turn the error LED off, the LED task takes over from here
    if(!waiting) BOARD_LED_ERR_OFF();
}

void LED_ethPacketReceivedHook(){
    ethLEDTime = LED_BLINK_TIME;
    BOARD_LED_ETH_TOGGLE();
}

void LED_minPacketReceivedHook(){
    minLEDTime = LED_BLINK_TIME;
    BOARD_LED_MIN_TOGGLE();
}

void LED_errorFlashHook(){
    errLEDTime = LED_BLINK_TIME;
    BOARD_LED_ERR_ON();
    BOARD_LED_MIN_OFF();
    BOARD_LED_ETH_OFF();
}

void LED_showCode(uint8_t * code){
    uint8_t currentPos = 0;
    
    //turn off all LEDs
    BOARD_LED_MIN_OFF();
    BOARD_LED_ETH_OFF();
    BOARD_LED_ERR_OFF();
    
    //allows the debugger to skip out of this loop if desired
    unsigned cont = 1;
    while(cont){
        switch(code[currentPos]){
            case 0:     //short flash
                BOARD_LED_ERR_ON();
                SYS_waitCP0(LED_CODE_0_TIME);
                BOARD_LED_ERR_OFF();
                break;
                
            case 1:     //long flash
                BOARD_LED_ERR_ON();
                SYS_waitCP0(LED_CODE_1_TIME);
                BOARD_LED_ERR_OFF();
                break;
                
            case 0xfe:  //inter-character pause
                SYS_waitCP0(LED_CODE_IC_PAUSE_TIME);
                currentPos ++;
                continue;
                
            case 0xff:  //sequence end
                SYS_waitCP0(LED_CODE_END_TIME);
                currentPos = 0;
                continue;
                
            default:
                currentPos = 0;
                continue;
        }
        currentPos ++;
        SYS_waitCP0(LED_CODE_IB_PAUSE_TIME);
    }
}