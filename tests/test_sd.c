/*
 * The SD card driver (Modules/Pic32FastSd/mmcpic32.c) with the FS task (FS.c) on top, against a card that is simulated
 * at the bytes on the SPI bus: what happens when the card is slow, restarts, is left in the middle of a write or stops
 * answering. Time passes with the SPI bytes (SPI_BYTES_PER_TICK), so the driver's timeouts run out.
 *
 * The tests of the recovery are XFAIL_FASTSD: they show bugs of the driver as it is committed in the library and pass
 * with its uncommitted fixes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xc.h>
#include "test.h"
#include "stub_rtos.h"
#include "FreeRTOS.h"
#include "task.h"
#include "SPI.h"
#include "ff.h"
#include "diskio.h"
#include "FS.h"

DSTATUS disk_uninitialize(BYTE drive);
void disk_setSPIHandle(SPIHandle_t * handle);

//------------------------------------------------------------------------------------------------------ the simulated card
#define SECTORS             64
#define SPI_BYTES_PER_TICK  20

enum{ CARD_COMMAND, CARD_WRITE_WAIT, CARD_WRITE_DATA };
static struct{
    unsigned powered;               //0: the card answers nothing (the line stays high)
    unsigned idle;                  //the card wants to be initialised (after power up, a restart or CMD0)
    int initPolls;                  //ACMD41 calls until it leaves the idle state. < 0: never
    int initPollsLeft;
    unsigned appCommand;
    unsigned state;
    uint8_t command[6];
    unsigned commandLength;
    uint8_t out[1100];              //what the card sends next
    unsigned outLength, outPosition;
    unsigned reading;               //in a multiple block read
    unsigned multiWrite;
    uint32_t sector;
    uint8_t block[514];
    unsigned blockLength;
    unsigned busyMs;                //how long the card is busy after a written block
    TickType_t busyUntil;
    unsigned busyAfterOutput;
    int rejectBlock;                //the n-th block from now is answered with "write error" (1: the next one)
    uint8_t data[SECTORS][512];
    //what was seen
    unsigned resets, bytes, blocksWritten;
} card;

static unsigned spiBytes;

static void cardPowerUp(void){
    card.powered = 1;
    card.idle = 1;
    card.state = CARD_COMMAND;
    card.commandLength = card.outLength = card.outPosition = 0;
    card.reading = card.multiWrite = 0;
    card.busyUntil = 0;
    card.initPollsLeft = card.initPolls;
}
//a dip of its supply: the card starts again and wants to be initialised
static void cardRestarts(void){ cardPowerUp(); }

static void queue(uint8_t byte){ card.out[card.outLength++] = byte; }
static void queueBlock(uint32_t sector){
    queue(0xff);
    queue(0xfe);
    for(unsigned i = 0; i < 512; i++) queue(sector < SECTORS ? card.data[sector][i] : 0);
    queue(0x12); queue(0x34);
}

static void runCommand(void){
    unsigned index = card.command[0] & 0x3f;
    uint32_t argument = ((uint32_t) card.command[1] << 24) | ((uint32_t) card.command[2] << 16) | ((uint32_t) card.command[3] << 8) | card.command[4];
    unsigned app = card.appCommand;
    card.appCommand = 0;
    card.outLength = card.outPosition = 0;
    card.reading = 0;
    queue(0xff);                                            //the answer comes a byte later

    if(index == 0){
        card.resets++;
        card.idle = 1;
        card.initPollsLeft = card.initPolls;
        queue(0x01);
    }else if(index == 8){
        queue(card.idle); queue(0); queue(0); queue(0x01); queue(0xaa);
    }else if(index == 55){
        card.appCommand = 1;
        queue(card.idle);
    }else if(index == 41 && app){
        if(card.initPollsLeft >= 0 && card.initPollsLeft-- == 0) card.idle = 0;
        queue(card.idle);
    }else if(index == 58){
        queue(card.idle); queue(0xc0); queue(0xff); queue(0x80); queue(0x00);     //a block addressed card
    }else if(index == 12){
        queue(0xff); queue(0x00);
    }else if(card.idle){
        queue(0x05);                                        //idle, illegal command: reads and writes need the card initialised
    }else if(index == 17){
        queue(0x00);
        queueBlock(argument);
    }else if(index == 18){
        queue(0x00);
        card.reading = 1;
        card.sector = argument;
        queueBlock(card.sector++);
    }else if(index == 24 || index == 25){
        queue(0x00);
        card.state = CARD_WRITE_WAIT;
        card.multiWrite = (index == 25);
        card.sector = argument;
    }else if(index == 23 && app){
        queue(0x00);
    }else{
        queue(0x04);
    }
}

static uint8_t cardExchange(uint8_t in){
    card.bytes++;
    if(!card.powered) return 0xff;
    if(rtos_ticks < card.busyUntil) return 0x00;            //busy: the line is held low, nothing is taken

    if(card.state == CARD_WRITE_DATA){
        card.block[card.blockLength++] = in;
        if(card.blockLength == 514){
            card.outLength = card.outPosition = 0;
            if(card.rejectBlock > 0 && --card.rejectBlock == 0){
                queue(0x0d);                                //write error. In a multiple block write the card goes on waiting
            }else{
                if(card.sector < SECTORS) memcpy(card.data[card.sector], card.block, 512);
                card.sector++;
                card.blocksWritten++;
                queue(0x05);
                card.busyAfterOutput = 1;
            }
            card.state = card.multiWrite ? CARD_WRITE_WAIT : CARD_COMMAND;
        }
        return 0xff;
    }

    //what the card has to say comes first (the driver sends 0xff meanwhile)
    uint8_t out = 0xff;
    unsigned sending = card.outPosition < card.outLength;
    if(sending){
        out = card.out[card.outPosition++];
        if(card.outPosition == card.outLength){
            if(card.busyAfterOutput){
                card.busyAfterOutput = 0;
                card.busyUntil = rtos_ticks + card.busyMs;
            }else if(card.reading){
                card.outLength = card.outPosition = 0;
                queueBlock(card.sector++);
            }
        }
    }

    if(card.state == CARD_WRITE_WAIT){
        //Waiting for data: only the tokens count. In a multiple block write the card stays here until the stop token,
        //whatever else is sent, commands included
        if(in == (card.multiWrite ? 0xfc : 0xfe)){
            card.state = CARD_WRITE_DATA;
            card.blockLength = 0;
        }else if(card.multiWrite && in == 0xfd){
            card.state = CARD_COMMAND;
            card.multiWrite = 0;
            card.busyUntil = rtos_ticks + card.busyMs;
        }
        return out;
    }

    //a command: six bytes, the first one 01xxxxxx
    if(card.commandLength > 0 || (in & 0xc0) == 0x40){
        card.command[card.commandLength++] = in;
        if(card.commandLength == 6){
            card.commandLength = 0;
            runCommand();
        }
        return 0xff;
    }
    return out;
}

//------------------------------------------------------------------------------------- what the driver and the FS task use
static volatile uint32_t spiStatus;
static SPIHandle_t spi = {.STAT = &spiStatus};

uint8_t SPI_send(SPIHandle_t * handle, uint8_t data){
    if(++spiBytes % SPI_BYTES_PER_TICK == 0) rtos_ticks++;
    return cardExchange(data);
}
void SPI_sendBytes(SPIHandle_t * handle, uint8_t * data, uint32_t length, unsigned writeEnable, unsigned dummy, DMAIRQHandler_t function, void * context){
    for(uint32_t i = 0; i < length; i++){
        uint8_t in = SPI_send(handle, dummy ? 0xff : data[i]);
        if(writeEnable) data[i] = in;
    }
}
void SPI_setCLKFreq(SPIHandle_t * handle, uint32_t frequency){}
SPIHandle_t * SYS_initSpi(uint32_t module, volatile uint32_t * sdoPin, uint8_t sdiPin, uint8_t mode, uint32_t frequency){ return &spi; }

static unsigned cardInSlot = 1, mounts, unmounts, bootfileChecks;
unsigned BOARD_isCardPresent(void){ return cardInSlot; }
//1 is the FS task, 2 somebody else (the driver asks the FS task whether the card is there, see FS_clearPowerTimeout)
static uintptr_t currentTask = 1;
TaskHandle_t xTaskGetCurrentTaskHandle(void){ return (TaskHandle_t) currentTask; }
FRESULT f_mount(FATFS * fs, const TCHAR * path, BYTE option){ if(fs != NULL) mounts++; else unmounts++; return FR_OK; }
FRESULT f_chdir(const TCHAR * path){ return FR_OK; }
void BL_markBootfileDone(void){ bootfileChecks++; }

//--------------------------------------------------------------------------------------------------------------- helpers
static uint8_t pattern[8 * 512], readBack[8 * 512];

static void runFsTask(unsigned count);

//a card in the slot, initialised and mounted by the FS task; the test goes on as another task
static void setup(void){
    for(unsigned i = 0; i < sizeof(pattern); i++) pattern[i] = (uint8_t) (i * 13 + (i >> 9));
    for(unsigned s = 0; s < SECTORS; s++) memset(card.data[s], s, 512);
    card.initPolls = 3;
    cardPowerUp();
    runFsTask(4);
    CHECK_EQ(disk_status(0), 0);
    currentTask = 2;
}

static SdDiag_t diag(void){
    SdDiag_t d;
    CHECK_EQ(disk_ioctl(0, SD_DIAG_IOCTL, &d), RES_OK);
    return d;
}

//the FS task: runs until the given number of its waits is over. onPoll is called in every wait
static void (*onPoll)(unsigned poll);
static unsigned polls, pollLimit;
static void countPoll(TickType_t ticks){
    polls++;
    if(onPoll != NULL) onPoll(polls);
    if(polls >= pollLimit) task_stop();
}
static void runFsTask(unsigned count){
    polls = 0;
    pollLimit = count;
    rtos_onDelay = countPoll;
    currentTask = 1;
    task_call(FS_task, NULL);
    rtos_onDelay = NULL;
}

//-------------------------------------------------------------------------------------------------------- the driver alone
TEST(initialise_read_and_write){
    setup();
    CHECK_EQ(disk_status(0), 0);
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_OK);
    CHECK_EQ(readBack[0], 5); CHECK_EQ(readBack[511], 5);
    CHECK_EQ(disk_read(0, readBack, 7, 3), RES_OK);
    CHECK_EQ(readBack[0], 7); CHECK_EQ(readBack[512], 8); CHECK_EQ(readBack[1535], 9);

    CHECK_EQ(disk_write(0, pattern, 20, 1), RES_OK);
    CHECK_EQ(disk_write(0, pattern + 512, 30, 4), RES_OK);
    CHECK_MEM(card.data[20], pattern, 512);
    CHECK_MEM(card.data[30], pattern + 512, 512);
    CHECK_MEM(card.data[33], pattern + 4 * 512, 512);
    CHECK_EQ(disk_read(0, readBack, 30, 4), RES_OK);
    CHECK_MEM(readBack, pattern + 512, 4 * 512);
    //the card is back to taking commands after the multiple block write
    CHECK_EQ(card.state, CARD_COMMAND);
}

TEST(no_card_is_not_initialised){
    card.powered = 0;
    cardInSlot = 0;
    runFsTask(2);
    CHECK(disk_initialize(0) & STA_NOINIT);
    CHECK_EQ(disk_read(0, readBack, 0, 1), RES_NOTRDY);
}

XFAIL_FASTSD(slow_card_is_waited_for, "the driver waits 100 ms for a card that is busy writing (the specification allows 250 to 500 ms), "
        "gives the write up and leaves the card in the multiple block write, where it takes no command any more"){
    setup();
    card.busyMs = 300;
    CHECK_EQ(disk_write(0, pattern, 10, 6), RES_OK);
    CHECK_MEM(card.data[15], pattern + 5 * 512, 512);
    CHECK_EQ(disk_write(0, pattern, 3, 1), RES_OK);
    CHECK_EQ(disk_read(0, readBack, 10, 6), RES_OK);
    CHECK_MEM(readBack, pattern, 6 * 512);
    CHECK_EQ(diag().writeErrors, 0);
    CHECK_EQ(card.resets, 1);
}

XFAIL_FASTSD(card_that_restarted_is_initialised_again, "nothing initialises the card a second time: after a restart of the card every "
        "read and write fails until the power is switched off"){
    setup();
    cardRestarts();
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_OK);
    CHECK_EQ(readBack[100], 5);
    CHECK_EQ(disk_write(0, pattern, 6, 2), RES_OK);
    CHECK_MEM(card.data[7], pattern + 512, 512);

    SdDiag_t d = diag();
    CHECK_EQ(d.readErrors, 1); CHECK_EQ(d.writeErrors, 0); CHECK_EQ(d.recoveries, 1); CHECK_EQ(d.recoveriesFailed, 0);
    CHECK_EQ(d.lastWasWrite, 0); CHECK_EQ(d.lastStage, 2); CHECK_EQ(d.lastCommand, 17); CHECK_EQ(d.lastValue, 0x05); CHECK_EQ(d.lastSector, 5);
    CHECK_EQ(d.notInitialised, 0);
}

XFAIL_FASTSD(card_that_restarted_during_writes, "as above, for a write"){
    setup();
    cardRestarts();
    CHECK_EQ(disk_write(0, pattern, 6, 3), RES_OK);
    CHECK_MEM(card.data[8], pattern + 2 * 512, 512);
    SdDiag_t d = diag();
    CHECK_EQ(d.writeErrors, 1); CHECK_EQ(d.recoveries, 1); CHECK_EQ(d.lastWasWrite, 1); CHECK_EQ(d.lastCommand, 25); CHECK_EQ(d.lastSector, 6);
}

XFAIL_FASTSD(rejected_block_is_written_again, "a block the card does not accept fails the write for good"){
    setup();
    card.rejectBlock = 3;
    CHECK_EQ(disk_write(0, pattern, 40, 5), RES_OK);
    for(unsigned i = 0; i < 5; i++) CHECK_MEM(card.data[40 + i], pattern + i * 512, 512);
    SdDiag_t d = diag();
    CHECK_EQ(d.writeErrors, 1); CHECK_EQ(d.recoveries, 1); CHECK_EQ(d.lastStage, 4); CHECK_EQ(d.lastValue, 0x0d);
    //and the card takes commands again
    CHECK_EQ(disk_read(0, readBack, 40, 1), RES_OK);
    CHECK_EQ(card.state, CARD_COMMAND);
}

XFAIL_FASTSD(card_left_in_a_multiple_block_write_is_brought_back, "a card that still waits for the blocks of a write takes no command, "
        "and nothing ends that"){
    setup();
    //as the old 100 ms timeout left it
    card.state = CARD_WRITE_WAIT;
    card.multiWrite = 1;
    card.sector = 50;
    CHECK_EQ(disk_read(0, readBack, 9, 2), RES_OK);
    CHECK_EQ(readBack[0], 9); CHECK_EQ(readBack[1023], 10);
    CHECK_EQ(diag().recoveries, 1);
    CHECK_EQ(card.data[50][0], 50);                         //nothing was written by the way
}

XFAIL_FASTSD(dead_card_is_given_up_and_can_be_initialised_later, "the driver goes on believing that the card is initialised"){
    setup();
    card.powered = 0;
    TickType_t start = rtos_ticks;
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_ERROR);
    CHECK(rtos_ticks - start < 3000);
    CHECK(disk_status(0) & STA_NOINIT);
    SdDiag_t d = diag();
    CHECK_EQ(d.readErrors, 1); CHECK_EQ(d.recoveries, 0); CHECK_EQ(d.recoveriesFailed, 1); CHECK_EQ(d.notInitialised, 1);

    //refused at once from now on, without a byte on the bus
    unsigned bytes = card.bytes;
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_NOTRDY);
    CHECK_EQ(disk_write(0, pattern, 5, 1), RES_NOTRDY);
    CHECK_EQ(card.bytes, bytes);

    cardPowerUp();
    CHECK_EQ(disk_initialize(0), 0);
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_OK);
    CHECK_EQ(readBack[0], 5);
}

XFAIL_FASTSD(card_that_never_leaves_idle_is_given_up_after_a_second, "the initialisation counts 1000 tries with a variable no timer "
        "decrements; with a card that is busy as well that takes minutes"){
    card.initPolls = -1;
    cardPowerUp();
    cardInSlot = 0;
    runFsTask(2);
    TickType_t start = rtos_ticks;
    CHECK(disk_initialize(0) & STA_NOINIT);
    TickType_t taken = rtos_ticks - start;
    CHECK(taken >= 1000);
    CHECK(taken < 1500);
}

XFAIL_FASTSD(blocked_spi_receiver_is_released, "an overflow of the SPI receiver is never cleared"){
    setup();
    spiStatus = _SPI1STAT_SPIROV_MASK | 0x1000;
    cardRestarts();                                         //(the simulated bus doesn't block; any error starts the recovery)
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_OK);
    CHECK_EQ(spiStatus, 0x1000);
    CHECK_EQ(diag().spiOverflows, 1);
}

//------------------------------------------------------------------------------------------------------------- the FS task
TEST(fs_task_mounts_the_card){
    FsState_t state;
    card.initPolls = 3;
    cardPowerUp();
    runFsTask(4);
    FS_getState(&state);
    CHECK_EQ(mounts, 1); CHECK_EQ(bootfileChecks, 1);
    CHECK_EQ(state.present, 1); CHECK_EQ(state.ready, 1); CHECK_EQ(state.lost, 0); CHECK_EQ(state.mounts, 1);
    CHECK_EQ(disk_status(0), 0);
    CHECK_EQ(FS_clearPowerTimeout(), 1);
}

TEST(fs_task_without_a_card){
    FsState_t state;
    cardInSlot = 0;
    runFsTask(10);
    FS_getState(&state);
    CHECK_EQ(mounts, 0);
    CHECK_EQ(state.present, 0); CHECK_EQ(state.ready, 0);
    CHECK_EQ(card.bytes, 0);
}

//the card stops answering while it is mounted, a read fails, and two seconds later the card is back
static unsigned stateWhileLost, readsRefused;
static void loseTheCard(unsigned poll){
    if(poll == 5){
        card.powered = 0;
        CHECK_EQ(disk_read(0, readBack, 5, 1), RES_ERROR);
    }
    if(poll == 30){
        FsState_t state;
        FS_getState(&state);
        stateWhileLost = state.lost && !state.ready && state.lostCount == 1;
        readsRefused = (disk_read(0, readBack, 5, 1) == RES_NOTRDY);
    }
    if(poll == 45) cardPowerUp();
}
XFAIL_FASTSD(fs_task_initialises_a_card_the_driver_gave_up, "the driver never gives a card up, so the task has nothing to go by"){
    FsState_t state;
    card.initPolls = 3;
    for(unsigned s = 0; s < SECTORS; s++) memset(card.data[s], s, 512);
    cardPowerUp();
    onPoll = loseTheCard;
    runFsTask(80);
    FS_getState(&state);
    CHECK(stateWhileLost);
    CHECK(readsRefused);
    CHECK_EQ(state.lost, 0); CHECK_EQ(state.ready, 1); CHECK_EQ(state.lostCount, 1);
    CHECK_EQ(disk_status(0), 0);
    CHECK_EQ(disk_read(0, readBack, 5, 1), RES_OK);
    CHECK_EQ(readBack[0], 5);
    //the volume was not mounted a second time (FatFs reads it in again by itself), and nothing was unmounted
    CHECK_EQ(mounts, 1); CHECK_EQ(unmounts, 0); CHECK_EQ(bootfileChecks, 1);
}

//a card that is pulled is unmounted, a new one mounted
static void swapTheCard(unsigned poll){
    if(poll == 5) cardInSlot = 0;
    if(poll == 10){ cardPowerUp(); cardInSlot = 1; }
}
TEST(fs_task_card_pulled_and_put_back){
    FsState_t state;
    card.initPolls = 3;
    cardPowerUp();
    onPoll = swapTheCard;
    runFsTask(20);
    FS_getState(&state);
    CHECK_EQ(mounts, 2); CHECK_EQ(unmounts, 1);
    CHECK_EQ(state.ready, 1); CHECK_EQ(state.mounts, 2);
    CHECK_EQ(card.resets, 2);
}
