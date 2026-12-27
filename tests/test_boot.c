/*
 * Boot.c with the Cypress bootloader host (cybtldr_*.c) and its connection to the serial link (communication_api.c):
 * flashing a .cyacd image to the UD3. The other end is a small simulation of the UD3's bootloader behind the raw
 * mode of the serial link (uart_onRawWrite / uart_onRawRead of the stubs).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "min_frame.h"
#include "stub_rtos.h"
#include "stub_drivers.h"
#include "stub_fs.h"
#include "FiberComms.h"
#include "min_id.h"
#include "SerialLink.h"
#include "Boot.h"
#include "UD3.h"
#include "communication_api.h"
#include "cybtldr_api.h"
#include "cybtldr_command.h"
#include "cybtldr_parse.h"

extern TERMINAL_HANDLE * TERM_handle;

//------------------------------------------------------------------------------------------- simulation of the bootloader
#define ROWS        256
#define ROW_SIZE    288
#define SILICON_ID  0x2e16a069u
#define LOG         "/UD3_flash.log"

static struct{
    uint8_t flash[2][ROWS][ROW_SIZE];
    uint16_t size[2][ROWS];
    uint8_t pending[ROW_SIZE * 2];
    unsigned pendingLength;
    uint8_t answer[64];
    unsigned answerLength, answerRead;
    unsigned entered, left, commands, sizeQueries, programmed, longest, borrowed, syncs;
    //faults
    int silent, corruptRow, firstStatus, firmwareRuns;
    unsigned answerDelay;       //the answer arrives after this many tries to read it
    uint32_t siliconId, version;
    unsigned lastRow;
} ud3 = {.corruptRow = -1, .siliconId = SILICON_ID, .version = 0x010203, .lastRow = ROWS - 1};

static TickType_t lastWrittenAt;

static uint16_t sum(const uint8_t * data, unsigned length){
    uint16_t s = 0;
    while(length--) s += *data++;
    return -s;
}

static void answer(uint8_t status, const void * data, unsigned length){
    uint8_t * a = ud3.answer;
    a[0] = 1; a[1] = status; a[2] = length; a[3] = 0;
    memcpy(&a[4], data, length);
    uint16_t checksum = sum(a, 4 + length);
    a[4 + length] = checksum; a[5 + length] = checksum >> 8; a[6 + length] = 0x17;
    ud3.answerLength = 7 + length;
}

static unsigned readTries;

//a packet the firmware queued on the serial link in raw mode
static void ud3Write(const uint8_t * packet, uint32_t length, unsigned freeAfterSend){
    CHECK_EQ(SERIAL_isRawMode(), 1);
    lastWrittenAt = rtos_ticks;
    ud3.commands++;
    if(!freeAfterSend) ud3.borrowed++;
    readTries = 0;
    if(length > ud3.longest) ud3.longest = length;

    //the packet itself: start, command, length, data, checksum, end
    unsigned dataLength = packet[2] | (packet[3] << 8);
    const uint8_t * data = &packet[4];
    CHECK_EQ(packet[0], 0x01);
    CHECK_EQ(length, dataLength + 7);
    CHECK_EQ(packet[length - 1], 0x17);
    CHECK_EQ(packet[length - 3] | (packet[length - 2] << 8), sum(packet, length - 3));

    ud3.answerLength = 0;
    ud3.answerRead = 0;
    if(ud3.silent) return;
    unsigned row = data[1] | (data[2] << 8);
    switch(packet[1]){
        case 0x38:{     //enter
            uint32_t id = ud3.siliconId, version = ud3.version;
            uint8_t info[8] = {id, id >> 8, id >> 16, id >> 24, 0, version, version >> 8, version >> 16};
            ud3.entered++;
            ud3.pendingLength = 0;                              //a new start: data of an unfinished row is forgotten
            answer(0, info, 8);
            break;
        }
        case 0x32:{     //flash size
            uint8_t range[4] = {0, 0, ud3.lastRow, ud3.lastRow >> 8};
            ud3.sizeQueries++;
            answer(0, range, 4);
            break;
        }
        case 0x37:      //data of a row
            memcpy(&ud3.pending[ud3.pendingLength], data, dataLength);
            ud3.pendingLength += dataLength;
            answer(0, NULL, 0);
            break;
        case 0x39:      //program
            memcpy(&ud3.pending[ud3.pendingLength], &data[3], dataLength - 3);
            ud3.pendingLength += dataLength - 3;
            CHECK(data[0] < 2 && row < ROWS && ud3.pendingLength <= ROW_SIZE);
            memcpy(ud3.flash[data[0]][row], ud3.pending, ud3.pendingLength);
            ud3.size[data[0]][row] = ud3.pendingLength;
            if(ud3.corruptRow == (int) row) ud3.flash[data[0]][row][5] ^= 1;
            ud3.pendingLength = 0;
            ud3.programmed++;
            answer(ud3.firstStatus, NULL, 0);
            break;
        case 0x3a:{     //checksum of a row
            uint8_t checksum = sum(ud3.flash[data[0]][row], ud3.size[data[0]][row]);
            answer(0, &checksum, 1);
            break;
        }
        case 0x3b:      //exit
            ud3.left++;
            break;
        case 0x35:      //sync, outside of a session (the probe): "error: data". The UD3's firmware doesn't answer it
            ud3.syncs++;
            if(!ud3.firmwareRuns) answer(4, NULL, 0);
            break;
        default: FAIL("unknown bootloader command 0x%02x", packet[1]);
    }
}

//the firmware takes what has arrived of the answer
static uint32_t ud3Read(uint8_t * dst, uint32_t length){
    if(readTries++ < ud3.answerDelay) return 0;
    uint32_t available = ud3.answerLength - ud3.answerRead;
    if(length > available) length = available;
    memcpy(dst, &ud3.answer[ud3.answerRead], length);
    ud3.answerRead += length;
    return length;
}

//--------------------------------------------------------------------------------------------------------- .cyacd images
static char image[40000];

static void imageStart(const char * lineEnd){ sprintf(image, "%08X0000%s", SILICON_ID, lineEnd); }

static uint8_t pattern(unsigned array, unsigned row, unsigned i){ return array * 91 + row * 13 + i * 3; }

static void imageRow(unsigned array, unsigned row, unsigned size, const char * lineEnd){
    char * end = image + strlen(image);
    uint8_t s = array + row + (row >> 8) + size + (size >> 8);
    end += sprintf(end, ":%02X%04X%04X", array, row, size);
    for(unsigned i = 0; i < size; i++){
        end += sprintf(end, "%02X", pattern(array, row, i));
        s += pattern(array, row, i);
    }
    sprintf(end, "%02X%s", (uint8_t) -s, lineEnd);
}

static void checkRow(unsigned array, unsigned row, unsigned size){
    CHECK_EQ(ud3.size[array][row], size);
    for(unsigned i = 0; i < size; i++) CHECK_EQ(ud3.flash[array][row][i], pattern(array, row, i));
}

static void setup(void){
    rtos_schedulerState = taskSCHEDULER_NOT_STARTED;
    heap_fill = 0;
    COMMS_init();
    heap_fill = 0xa5;
    rtos_schedulerState = taskSCHEDULER_RUNNING;
    uart_queuedCount = 0;
    uart_clearText();
    uart_onRawWrite = ud3Write;
    uart_onRawRead = ud3Read;
}

//flashes the image, returns the CYRET code
static int flash(void){
    fs_addText("/fw.cyacd", image);
    setup();
    unsigned blocks = heap_blocks();
    uint16_t result = 0xffff;
    CHECK_EQ(BOOT_flashUD3("/fw.cyacd", &result), BOOT_RESULT_DONE);
    CHECK_EQ(heap_blocks(), blocks);
    CHECK_EQ(fs_openFiles(), 0);
    CHECK_EQ(SERIAL_isRawMode(), 0);
    return result;
}

//--------------------------------------------------------------------------------------------------------- whole flashes
static struct{ BOOT_PHASE phase; uint32_t done, total; } reports[16];
static unsigned reportCount;
static void *reportContext;
static void report(BOOT_PHASE phase, uint32_t done, uint32_t total, void * context){
    reportContext = context;
    if(reportCount < 16){ reports[reportCount].phase = phase; reports[reportCount].done = done; reports[reportCount].total = total; }
    reportCount++;
}

TEST(flash_reports_its_progress){
    imageStart("\r\n");
    for(unsigned row = 20; row < 24; row++) imageRow(0, row, 288, "\r\n");
    fs_addText("/fw.cyacd", image);
    setup();
    uint32_t size = strlen(image);
    uint16_t result = 0xffff;
    reportCount = 0;
    CHECK_EQ(BOOT_flashUD3WithProgress("/fw.cyacd", &result, report, &result), BOOT_RESULT_DONE);
    CHECK_EQ(result, CYRET_SUCCESS);
    //entering the bootloader, the first row is about to be written, all rows are through
    CHECK(reportCount >= 3 && reportCount <= 16);
    CHECK(reportContext == &result);
    CHECK_EQ(reports[0].phase, BOOT_PHASE_ENTER);
    CHECK_EQ(reports[1].phase, BOOT_PHASE_WRITE);
    CHECK(reports[1].done > 0 && reports[1].done < size / 4);       //the header line is read
    CHECK_EQ(reports[1].total, size);
    CHECK_EQ(reports[reportCount - 1].done, size);
    CHECK_EQ(reports[reportCount - 1].total, size);
    for(unsigned i = 2; i < reportCount; i++) CHECK(reports[i].done >= reports[i - 1].done);
}

//a flash that fails doesn't report that it is through
TEST(failed_flash_does_not_report_the_end){
    fs_addText("/fw.cyacd", "this is no image\r\n");
    setup();
    uint16_t result = 0;
    reportCount = 0;
    CHECK_EQ(BOOT_flashUD3WithProgress("/fw.cyacd", &result, report, NULL), BOOT_RESULT_DONE);
    CHECK(result != CYRET_SUCCESS);
    for(unsigned i = 0; i < reportCount && i < 16; i++) CHECK(reports[i].total == 0 || reports[i].done < reports[i].total);
}

TEST(flash_writes_every_row){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    imageRow(0, 21, 288, "\r\n");
    imageRow(0, 255, 288, "\r\n");
    imageRow(1, 0, 256, "\r\n");
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(ud3.programmed, 4);
    checkRow(0, 20, 288);
    checkRow(0, 21, 288);
    checkRow(0, 255, 288);
    checkRow(1, 0, 256);
    CHECK_EQ(ud3.entered, 1);
    CHECK_EQ(ud3.left, 1);
    CHECK_EQ(ud3.sizeQueries, 2);                               //once per array
    CHECK(ud3.longest <= 255);
    CHECK_CONTAINS(fs_content(LOG), "Finished with no errors");
}

TEST(flash_last_line_without_line_ending){
    imageStart("\r\n");
    imageRow(0, 20, 288, "");
    CHECK_EQ(flash(), CYRET_SUCCESS);
    checkRow(0, 20, 288);
}

//socket 0 "loader", then Ctrl-C and the command "bootloader" for the UD3's terminal, 3 s before the protocol starts
TEST(flash_sends_the_ud3_into_its_bootloader){
    MinFrame socket = minFrame_plain(MIN_ID_SOCKET, "\x00\x01loader\x00", 9);
    MinFrame terminal = minFrame_plain(MIN_ID_TERM, "\x03\r\nbootloader\r\n", 15);
    imageStart("\r\n");
    TickType_t begin = rtos_ticks;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(uart_queuedCount, 2);
    CHECK_EQ(uart_queued[0].length, socket.length);
    CHECK_MEM(uart_queued[0].data, socket.data, socket.length);
    CHECK_EQ(uart_queued[1].length, terminal.length);
    CHECK_MEM(uart_queued[1].data, terminal.data, terminal.length);
    CHECK(lastWrittenAt - begin >= 3000);
    CHECK_EQ(uart_flushes, 2);                                  //before and after the bootloader protocol
}

TEST(flash_wrong_device){
    ud3.siliconId = SILICON_ID + 1;
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_DEVICE);
    CHECK_EQ(ud3.programmed, 0);
    CHECK_EQ(ud3.left, 1);
    CHECK_CONTAINS(fs_content(LOG), "does not match the desired device");
}

TEST(flash_wrong_bootloader_version){
    ud3.version = 0x020000;
    imageStart("\r\n");
    CHECK_EQ(flash(), CYRET_ERR_VERSION);
}

TEST(flash_row_outside_the_flash){
    ud3.lastRow = 100;
    imageStart("\r\n");
    imageRow(0, 100, 288, "\r\n");
    imageRow(0, 101, 288, "\r\n");
    imageRow(0, 50, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_ROW);
    CHECK_EQ(ud3.programmed, 1);                                //nothing after the error
    CHECK_EQ(ud3.left, 1);
}

TEST(flash_verifies_every_row){
    ud3.corruptRow = 21;
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    imageRow(0, 21, 288, "\r\n");
    imageRow(0, 22, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_CHECKSUM);
    CHECK_EQ(ud3.programmed, 2);
    CHECK_CONTAINS(fs_content(LOG), "Unknown error: 8");
}

TEST(flash_error_of_the_bootloader){
    ud3.firstStatus = 0x0a;
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_BTLDR_MASK | 0x0a);
}

TEST(flash_ud3_does_not_answer){
    ud3.silent = 1;
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_COMM_MASK);
    CHECK_EQ(ud3.commands, 2);                                  //enter and exit
}

TEST(flash_damaged_row){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    image[strlen(image) - 6] = 0;                               //two bytes missing
    strcat(image, "\r\n");
    CHECK_EQ(flash(), CYRET_ERR_DATA);
    CHECK_EQ(ud3.programmed, 0);
}

TEST(flash_empty_file){
    CHECK_EQ(flash(), CYRET_ERR_EOF);
    CHECK_EQ(ud3.commands, 0);
}

TEST(flash_without_file_or_log){
    setup();
    unsigned blocks = heap_blocks();
    CHECK_EQ(BOOT_flashUD3("/no.cyacd", NULL), BOOT_RESULT_NO_FILE);
    fs_addText("/fw.cyacd", "");
    fs_addDir(LOG);
    CHECK_EQ(BOOT_flashUD3("/fw.cyacd", NULL), BOOT_RESULT_NO_LOG);
    CHECK_EQ(uart_queuedCount, 0);                              //the UD3 is left alone
    CHECK_EQ(heap_blocks(), blocks);
    CHECK_EQ(fs_openFiles(), 0);
}

TEST(flash_without_memory){
    fs_addText("/fw.cyacd", "");
    setup();
    unsigned blocks = heap_blocks();
    heap_failAfter(3);                                          //two files and the line buffer
    CHECK_EQ(BOOT_flashUD3("/fw.cyacd", NULL), BOOT_RESULT_NO_MEMORY);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(heap_blocks(), blocks);
    CHECK_EQ(fs_openFiles(), 0);
}

//an image saved by an editor or checked out by git
TEST(flash_image_with_lf_line_endings){
    imageStart("\n");
    imageRow(0, 20, 288, "\n");
    imageRow(0, 21, 288, "\n");
    CHECK_EQ(flash(), CYRET_SUCCESS);
    checkRow(0, 20, 288);
    checkRow(0, 21, 288);
}

TEST(flash_image_with_empty_lines){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n\r\n");
    imageRow(0, 21, 288, "\r\n\r\n\n");
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(ud3.programmed, 2);
    checkRow(0, 21, 288);
}

//the header line is read before the UD3 is sent into its bootloader
TEST(flash_of_another_file_leaves_the_ud3_alone){
    strcpy(image, "hello\r\n");
    CHECK_EQ(flash(), CYRET_ERR_LENGTH);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(uart_flushes, 0);
    CHECK_EQ(ud3.commands, 0);
    CHECK_CONTAINS(fs_content(LOG), "Unknown error: 3");
}

//The Cypress host reuses its packet buffer and frees it right after the exit command, while the serial link only
//queues what it is given: every packet has to be queued as a copy that the send task frees
TEST(packets_are_queued_as_copies){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK(ud3.commands >= 5);
    CHECK_EQ(ud3.borrowed, 0);
}

//BOOT_commRead tries 400 times, one tick apart
TEST(flash_answer_at_the_last_try){
    ud3.answerDelay = 399;
    imageStart("\r\n");
    CHECK_EQ(flash(), CYRET_SUCCESS);
}

TEST(flash_answer_too_late){
    ud3.answerDelay = 400;
    imageStart("\r\n");
    CHECK_EQ(flash(), CYRET_ERR_COMM_MASK);
}

//the terminal ("boot") and every FTP client (FLASH) can start a flash, but there is one UD3 and one log file
static BOOT_RESULT secondFlash = BOOT_RESULT_DONE;
static void flashAgain(TickType_t ticks){
    if(ticks == 3000) secondFlash = BOOT_flashUD3("/fw.cyacd", NULL);   //while the first one waits for the UD3's bootloader
}

TEST(flash_while_another_one_runs_is_refused){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    rtos_onDelay = flashAgain;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(secondFlash, BOOT_RESULT_BUSY);
    CHECK_EQ(ud3.entered, 1);
    CHECK_EQ(uart_queuedCount, 2);
    rtos_onDelay = NULL;
    CHECK_EQ(BOOT_flashUD3("/fw.cyacd", NULL), BOOT_RESULT_DONE);       //free again afterwards...
    CHECK_EQ(BOOT_flashUD3("/no.cyacd", NULL), BOOT_RESULT_NO_FILE);    //...also after one that didn't start
    CHECK_EQ(BOOT_flashUD3("/fw.cyacd", NULL), BOOT_RESULT_DONE);
}

//--------------------------------------------------------------------------------- a UD3 that is in its bootloader already
extern volatile unsigned deviceReady;

//a UD3 that never answered and whose bootloader answers: nothing to send into the bootloader, nothing to wait for
TEST(flash_of_a_ud3_in_its_bootloader_starts_at_once){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    UD3_startMonitor();                             //the start-up is over, no ID: "noid"
    TickType_t begin = rtos_ticks;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(uart_queuedCount, 0);                  //no MIN frames
    CHECK(rtos_ticks - begin < 1000);
    CHECK_EQ(ud3.syncs, 1);
    CHECK_EQ(ud3.entered, 1);
    CHECK_EQ(ud3.left, 1);
    checkRow(0, 20, 288);
}

//...the same UD3 with a firmware that runs but never sent its ID: the usual way
TEST(flash_of_a_silent_ud3_without_bootloader_takes_the_usual_way){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    UD3_startMonitor();
    ud3.firmwareRuns = 1;
    TickType_t begin = rtos_ticks;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(uart_queuedCount, 2);
    CHECK(rtos_ticks - begin >= 3000);
    CHECK_EQ(ud3.syncs, 1);
    CHECK_EQ(ud3.entered, 1);
}

//a UD3 that is fine is not asked for its bootloader
TEST(flash_of_a_running_ud3_does_not_probe){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    UD3_startMonitor();
    deviceReady = 1;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(uart_queuedCount, 2);
    CHECK_EQ(ud3.syncs, 0);
}

//the bootloader probe (a silent UD3 is asked whether its bootloader runs) never gets into a flash
static int probeResult = 99;
static void probeNow(TickType_t ticks){
    if(ticks == 3000) probeResult = BOOT_probeBootloader();
}

TEST(probe_is_refused_while_a_flash_runs){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    rtos_onDelay = probeNow;
    CHECK_EQ(flash(), CYRET_SUCCESS);
    CHECK_EQ(probeResult, -1);
    CHECK_EQ(ud3.syncs, 0);
    CHECK_EQ(BOOT_isFlashRunning(), 0);
}

//the probe is a packet the bootloader accepts (start, length, checksum, end) and answers outside of a session
TEST(probe_is_answered_by_the_bootloader){
    setup();
    unsigned blocks = heap_blocks();
    CHECK_EQ(BOOT_probeBootloader(), 1);
    CHECK_EQ(ud3.syncs, 1);
    CHECK_EQ(ud3.entered, 0);
    CHECK_EQ(SERIAL_isRawMode(), 0);
    CHECK_EQ(heap_blocks(), blocks);
    ud3.silent = 1;
    CHECK_EQ(BOOT_probeBootloader(), 0);
    CHECK_EQ(BOOT_isFlashRunning(), 0);
}

//with too little heap the flash fails at some point, but it must not crash, leak or leave the serial link in raw mode
TEST(flash_with_any_allocation_failing){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    fs_addText("/fw.cyacd", image);
    setup();
    for(int allocations = 0; allocations < 100; allocations++){
        unsigned blocks = heap_blocks();
        uint16_t result = 0xffff;
        heap_failAfter(allocations);
        BOOT_RESULT started = BOOT_flashUD3("/fw.cyacd", &result);
        heap_failAfter(-1);
        CHECK_EQ(heap_blocks(), blocks);
        CHECK_EQ(fs_openFiles(), 0);
        CHECK_EQ(SERIAL_isRawMode(), 0);
        if(started == BOOT_RESULT_DONE && result == CYRET_SUCCESS){
            CHECK(allocations > 10);
            checkRow(0, 20, 288);
            return;
        }
    }
    FAIL("the flash never worked");
}

//--------------------------------------------------------------------------------------------------- "boot" in the terminal
static const char * command(const char * line){
    uart_clearText();
    TERM_processBuffer((uint8_t *) line, strlen(line), TERM_handle);
    return uart_text;
}

TEST(boot_command){
    imageStart("\r\n");
    imageRow(0, 20, 288, "\r\n");
    fs_addText("/my fw.cyacd", image);
    setup();
    CHECK_CONTAINS(command("boot \"/my fw.cyacd\"\r"), "Finished with no errors");
    checkRow(0, 20, 288);
    CHECK_CONTAINS(command("boot\r"), "boot [file]");
    CHECK_CONTAINS(command("boot -?\r"), "boot [file]");
    CHECK_CONTAINS(command("boot /no\r"), "Can't open \"/no\"");
}

TEST(boot_command_in_a_directory){
    imageStart("\r\n");
    fs_addDir("/fw");
    fs_addText("/fw/a.cyacd", image);
    setup();
    command("cd fw\r");
    CHECK_CONTAINS(command("boot a.cyacd\r"), "Finished with no errors");
    CHECK_CONTAINS(command("boot b.cyacd\r"), "Can't open \"/fw/b.cyacd\"");
    CHECK_CONTAINS(command("boot ../fw/a.cyacd\r"), "Finished with no errors");
}

//----------------------------------------------------------------------------------------------------- packets and parsing
TEST(packet_bytes){
    uint8_t packet[MAX_COMMAND_SIZE];
    unsigned long length, answerLength;
    CyBtldr_CreateEnterBootLoaderCmd(packet, &length, &answerLength);
    CHECK_EQ(length, 7);
    CHECK_EQ(answerLength, 15);
    CHECK_MEM(packet, "\x01\x38\x00\x00\xc7\xff\x17", 7);
    CyBtldr_CreateExitBootLoaderCmd(packet, &length, &answerLength);
    CHECK_EQ(length, 8);
    CHECK_MEM(packet, "\x01\x3b\x01\x00\x00\xc3\xff\x17", 8);
    CyBtldr_CreateProgramRowCmd(1, 0x0203, (uint8_t *) "\xaa\xbb", 2, packet, &length, &answerLength);
    CHECK_EQ(length, 12);
    CHECK_EQ(answerLength, 7);
    CHECK_MEM(packet, "\x01\x39\x05\x00\x01\x03\x02\xaa\xbb\x56\xfe\x17", 12);
}

TEST(packet_crc){
    CyBtldr_SetCheckSumType(CRC_CHECKSUM);
    CHECK_EQ(CyBtldr_ComputeChecksum((uint8_t *) "\x01\x38\x00\x00", 4), 0x09a0);
}

TEST(header){
    unsigned long id = 0;
    uint8_t revision = 0, checksumType = 9;
    CHECK_EQ(CyBtldr_ParseHeader(14, (uint8_t *) "2E16A0690701\r\n", &id, &revision, &checksumType), CYRET_SUCCESS);
    CHECK_EQ(id, SILICON_ID);
    CHECK_EQ(revision, 7);
    CHECK_EQ(checksumType, 1);
    CHECK_EQ(CyBtldr_ParseHeader(8, (uint8_t *) "2E16A069", &id, &revision, &checksumType), CYRET_ERR_LENGTH);
    CHECK_EQ(CyBtldr_ParseHeader(13, (uint8_t *) "2E16A06900000", &id, &revision, &checksumType), CYRET_ERR_LENGTH);
    CHECK_EQ(heap_blocks(), 0);
}

static int parseRow(const char * line, uint8_t * data, unsigned short * row, unsigned short * size){
    uint8_t array, checksum;
    int result = CyBtldr_ParseRowData(strlen(line), (uint8_t *) line, &array, row, data, size, &checksum);
    if(result == CYRET_SUCCESS){ CHECK_EQ(array, 1); CHECK_EQ(checksum, 0xee); }
    return result;
}

TEST(row){
    uint8_t * data = pvPortMalloc(300);
    unsigned short row, size;
    CHECK_EQ(parseRow(":0100FF0003aAbBcCEE", data, &row, &size), CYRET_SUCCESS);
    CHECK_EQ(row, 0xff);
    CHECK_EQ(size, 3);
    CHECK_MEM(data, "\xaa\xbb\xcc", 3);
    CHECK_EQ(parseRow(":0100FF0004AABBCCEE", data, &row, &size), CYRET_ERR_DATA);
    CHECK_EQ(parseRow("0100FF0003AABBCCEE", data, &row, &size), CYRET_ERR_CMD);
    CHECK_EQ(parseRow(":01", data, &row, &size), CYRET_ERR_LENGTH);
    CHECK_EQ(parseRow("", data, &row, &size), CYRET_ERR_LENGTH);
}

TEST(row_with_an_odd_number_of_digits){
    uint8_t * data = pvPortMalloc(300);
    unsigned short row, size;
    CHECK_EQ(parseRow(":0100FF0003AABBCCE", data, &row, &size), CYRET_ERR_LENGTH);
}
