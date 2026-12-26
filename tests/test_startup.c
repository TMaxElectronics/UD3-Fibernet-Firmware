/*
 * startup.c (with the real ini.c, min.c and FiberComms.c): config.ini, the wait for the UD3's ID, MAC address and serial
 * number, start of the network, check of a boot file.
 */
#include <stdio.h>
#include <string.h>
#include "test.h"
#include "min_frame.h"
#include "stub_rtos.h"
#include "stub_net.h"
#include "stub_drivers.h"
#include "stub_fs.h"
#include "FiberComms.h"
#include "min.h"
#include "min_id.h"
#include "startup.h"
#include "Boot.h"
#include "NetConfig.h"
#include "UD3.h"
#include "Bootfile.h"
#include "System.h"

extern uint32_t BL_result;
//the UD3's identity is read-only for the firmware's other files; the tests set it
extern volatile unsigned deviceReady;
#define UD3_name ((char *) UD3_getName())
#define UD3_sn ((char *) UD3_getSerial())
//the MAC address is read-only for the firmware's other files; the tests reset it
#define MAC_ADDRESS ((uint8_t *) NETCFG_getMac())
extern TERMINAL_HANDLE * TERM_handle;

//what the UD3 answers to MIN_ID_EVENT / EVENT_GET_INFO (UD3 firmware: struct __event_response, tsk_min.c)
static const uint8_t ID_RESPONSE[28] = {
    1, 1, 0, 0,                                     //event, struct version, 2 bytes padding
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, //unique ID
    'T','e','s','t',' ','c','o','i','l', 0, 0, 0, 0, 0, 0, 0
};
//the serial number is the CRC32 of the unique ID, without the final inversion: ~0x3fca88c5 (Python: zlib.crc32)
#define SERIAL_TEXT "c035773a"
static const uint8_t SERIAL_MAC[6] = {0xde, 0xad, 0x3a, 0x77, 0x35, 0xc0};
static const uint8_t DEFAULT_MAC[6] = {0xde, 0xad, 0xbe, 0xef, 0xfe, 0xed};

static unsigned delays;
static unsigned answerAfter;                        //delays until the UD3 answers, 0: never
static unsigned stopAfter;

static void fromUD3(const void * payload, unsigned length){
    MinFrame frame = minFrame_plain(MIN_ID_EVENT, payload, length);
    min_poll(COMMS_UART, frame.data, frame.length);
}
static void onDelay(TickType_t ticks){
    if(ticks < 10) return;                          //the single ticks in which a bootloader probe waits for its answer
    delays++;
    if(uart_queuedCount > 60) uart_queuedCount = 0;
    if(delays == answerAfter) fromUD3(ID_RESPONSE, sizeof(ID_RESPONSE));
    if(delays == stopAfter) task_stop();
}

static void boot(void){
    memcpy(MAC_ADDRESS, DEFAULT_MAC, 6);
    rtos_schedulerState = taskSCHEDULER_NOT_STARTED;
    heap_fill = 0;
    STARTUP_init();
    heap_fill = 0xa5;
    rtos_schedulerState = taskSCHEDULER_RUNNING;
    rtos_onDelay = onDelay;
    uart_queuedCount = 0;
    uart_clearText();
}
static void start(void){ boot(); task_run("startTsk"); }
//the task that watches the UD3 after the start-up, for this many of its rounds (one every 500 ms)
static void monitor(unsigned rounds){
    stopAfter = delays + rounds;
    task_run("ud3mon");
}

//---- the UD3's bootloader on the serial link: answers the probe (a "sync" packet) with "error: data"
static const uint8_t PROBE[7] = {0x01, 0x35, 0x00, 0x00, 0xca, 0xff, 0x17};
static const uint8_t PROBE_ANSWER[7] = {0x01, 0x04, 0x00, 0x00, 0xfb, 0xff, 0x17};
static unsigned bootloaderRuns, probes, probeAnswerRead;
static void bootloaderWrite(const uint8_t * data, uint32_t length, unsigned freeAfterSend){
    CHECK_EQ(length, sizeof(PROBE));
    CHECK_MEM(data, PROBE, sizeof(PROBE));
    CHECK_EQ(freeAfterSend, 1);
    probes++;
    probeAnswerRead = 0;
}
static uint32_t bootloaderRead(uint8_t * dst, uint32_t length){
    if(!bootloaderRuns) return 0;
    //the answer arrives in two parts
    uint32_t part = probeAnswerRead == 0 ? 3 : sizeof(PROBE_ANSWER) - probeAnswerRead;
    if(part > length) part = length;
    memcpy(dst, &PROBE_ANSWER[probeAnswerRead], part);
    probeAnswerRead += part;
    return part;
}
static void connectBootloader(unsigned runs){
    bootloaderRuns = runs;
    uart_onRawWrite = bootloaderWrite;
    uart_onRawRead = bootloaderRead;
}
static unsigned idRequests(void){
    MinFrame request = minFrame_plain(MIN_ID_EVENT, "\x01", 1);
    unsigned requests = 0;
    for(unsigned i = 0; i < uart_queuedCount; i++){
        requests += uart_queued[i].length == request.length && memcmp(uart_queued[i].data, request.data, request.length) == 0;
    }
    return requests;
}

//counts the alarms with this text queued for the UD3
static unsigned alarmCount(const char * text){
    unsigned count = 0;
    for(unsigned i = 0; i < uart_queuedCount; i++){
        if(uart_queued[i].data[3] == MIN_ID_ALARM && strcmp((char *) &uart_queued[i].data[10], text) == 0) count++;
    }
    return count;
}

TEST(id_response_layout_matches_the_ud3){
    CHECK_EQ(sizeof(EVENT_ID_RESPONSE), 28);
    CHECK_EQ(offsetof(EVENT_ID_RESPONSE, unique_id), 4);
    CHECK_EQ(offsetof(EVENT_ID_RESPONSE, udname), 12);
}

TEST(services_create_their_tasks){
    boot();
    CHECK(task_exists("Term"));
    CHECK(task_exists("fs Task"));
    CHECK(task_exists("startTsk"));
    CHECK(!task_exists("ftp Task"));
}

//------------------------------------------------------------------------------------------------------- the UD3's answer
TEST(ud3_id_sets_mac_name_and_serial_number){
    fs_addText("/config.ini", "");
    answerAfter = 5;
    start();
    CHECK_EQ(deviceReady, 1);
    CHECK_STR(UD3_name, "Test coil");
    CHECK_STR(UD3_sn, SERIAL_TEXT);
    CHECK_MEM(net_mac, SERIAL_MAC, 6);
    CHECK_EQ(net_initCount, 1);
    CHECK(task_exists("ftp Task") && task_exists("udpRecv") && task_exists("udpDisc") && task_exists("paCcount"));
    CHECK_STR(UD3_getStateName(), "ok");
    monitor(1);
    CHECK_EQ(led_waitingForID, 0);
    CHECK_EQ(alarmCount("FiberNet networking started"), 1);
}

TEST(id_is_requested_until_the_ud3_answers){
    MinFrame request = minFrame_plain(MIN_ID_EVENT, "\x01", 1);
    fs_addText("/config.ini", "");
    answerAfter = 5;
    start();
    unsigned requests = 0;
    for(unsigned i = 0; i < uart_queuedCount; i++){
        requests += uart_queued[i].length == request.length && memcmp(uart_queued[i].data, request.data, request.length) == 0;
    }
    CHECK_EQ(requests, 4);                          //the first delay is the start delay
}

TEST(network_starts_without_the_ud3_after_10_seconds){
    fs_addText("/config.ini", "");
    boot();
    TickType_t begin = rtos_ticks;
    CHECK_STR(UD3_getStateName(), "waiting");
    task_run("startTsk");
    CHECK_EQ(net_initCount, 1);
    CHECK_MEM(net_mac, DEFAULT_MAC, 6);
    CHECK_EQ(rtos_ticks - begin, 200 + 10000);
    CHECK_EQ(led_waitingForID, 1);
    CHECK(task_exists("ftp Task"));
    CHECK(task_exists("ud3mon"));
    CHECK_STR(UD3_getStateName(), "noid");
}

TEST(late_id_keeps_the_mac_address){
    fs_addText("/config.ini", "");
    answerAfter = 1 + 100 + 3;
    start();
    CHECK_EQ(deviceReady, 0);
    monitor(5);
    CHECK_EQ(deviceReady, 1);
    CHECK_STR(UD3_getStateName(), "ok");
    CHECK_STR(UD3_name, "Test coil");
    CHECK_STR(UD3_sn, SERIAL_TEXT);
    CHECK_MEM(MAC_ADDRESS, DEFAULT_MAC, 6);
    CHECK_EQ(led_waitingForID, 0);
}

//----------------------------------------------------------------------------------------- watching the UD3 afterwards
//a UD3 that never answered: the ID is still asked for twice a second, except in the rounds with a bootloader probe
TEST(silent_ud3_is_asked_for_its_id_and_probed){
    fs_addText("/config.ini", "");
    start();
    connectBootloader(0);
    uart_queuedCount = 0;
    unsigned flushes = uart_flushes;
    monitor(20);                                    //10 s: probes at 0 s and 5 s
    CHECK_EQ(probes, 2);
    CHECK_EQ(idRequests(), 18);
    CHECK_EQ(uart_flushes, flushes + 4);            //raw mode entered and left for each probe
    CHECK_EQ(SERIAL_isRawMode(), 0);
    CHECK_STR(UD3_getStateName(), "noid");
    CHECK_EQ(led_waitingForID, 1);
}

TEST(bootloader_that_answers_the_probe_is_reported){
    fs_addText("/config.ini", "");
    start();
    connectBootloader(1);
    monitor(1);
    CHECK_EQ(probes, 1);
    CHECK_STR(UD3_getStateName(), "bootloader");
    CHECK_EQ(net_initCount, 1);
    //the firmware is flashed and starts: its first frame ends the state, its ID makes it "ok"
    bootloaderRuns = 0;
    fromUD3("\x04", 1);
    CHECK_STR(UD3_getStateName(), "noid");
    fromUD3(ID_RESPONSE, sizeof(ID_RESPONSE));
    CHECK_STR(UD3_getStateName(), "ok");
    monitor(12);
    CHECK_EQ(probes, 1);
}

//the probe waits 100 ms for the answer
TEST(probe_gives_up_after_100_ms){
    boot();
    connectBootloader(0);
    TickType_t begin = rtos_ticks;
    CHECK_EQ(BOOT_probeBootloader(), 0);
    CHECK_EQ(rtos_ticks - begin, 100);
    bootloaderRuns = 1;
    begin = rtos_ticks;
    CHECK_EQ(BOOT_probeBootloader(), 1);
    CHECK_EQ(rtos_ticks - begin, 1);                //(the second part of the answer comes one tick later)
    CHECK_EQ(heap_blocks() > 0, 1);
}

//a UD3 that answers is never probed. While it is quiet (no host connected) it is asked for its ID after 2 s
TEST(quiet_ud3_is_asked_again_and_not_probed){
    fs_addText("/config.ini", "");
    answerAfter = 5;
    start();
    connectBootloader(1);
    uart_queuedCount = 0;
    monitor(4);                                     //0 to 1.5 s after its last frame
    CHECK_EQ(idRequests(), 0);
    monitor(2);
    CHECK_EQ(idRequests(), 2);
    fromUD3(ID_RESPONSE, sizeof(ID_RESPONSE));      //its answer
    uart_queuedCount = 0;
    monitor(3);
    CHECK_EQ(idRequests(), 0);
    CHECK_EQ(probes, 0);
    CHECK_STR(UD3_getStateName(), "ok");
}

//a UD3 that stops answering is "lost" after 10 s. That changes nothing on the network side
TEST(ud3_that_goes_silent_is_lost_and_comes_back){
    fs_addText("/config.ini", "");
    answerAfter = 5;
    start();
    connectBootloader(0);
    monitor(19);
    CHECK_STR(UD3_getStateName(), "ok");
    CHECK_EQ(probes, 0);
    monitor(3);
    CHECK_STR(UD3_getStateName(), "lost");
    CHECK_EQ(led_waitingForID, 1);
    CHECK_EQ(probes, 1);
    CHECK_EQ(deviceReady, 1);
    CHECK_STR(UD3_name, "Test coil");
    CHECK_STR(UD3_sn, SERIAL_TEXT);
    CHECK_MEM(net_mac, SERIAL_MAC, 6);
    CHECK_EQ(net_initCount, 1);
    CHECK_EQ(net_dhcpRestarts, 0);
    //any frame brings it back
    fromUD3("\x04", 1);
    CHECK_STR(UD3_getStateName(), "ok");
    monitor(1);
    CHECK_EQ(led_waitingForID, 0);
}

//...and if its bootloader answers then (a flash that went wrong), that is reported
TEST(lost_ud3_in_its_bootloader_is_reported){
    fs_addText("/config.ini", "");
    answerAfter = 5;
    start();
    connectBootloader(1);
    monitor(22);
    CHECK_STR(UD3_getStateName(), "bootloader");
    CHECK_STR(UD3_name, "Test coil");
    fromUD3(ID_RESPONSE, sizeof(ID_RESPONSE));
    CHECK_STR(UD3_getStateName(), "ok");
}

TEST(bad_id_responses_are_ignored){
    uint8_t response[28];
    boot();
    fromUD3(ID_RESPONSE, 27);                       //truncated
    CHECK_EQ(deviceReady, 0);
    memcpy(response, ID_RESPONSE, 28);
    response[1] = 2;                                //newer struct
    fromUD3(response, 28);
    CHECK_EQ(deviceReady, 0);
    fromUD3("", 0);
    fromUD3("\x04", 1);                             //another event
    CHECK_EQ(deviceReady, 0);
    fromUD3(ID_RESPONSE, 28);
    CHECK_EQ(deviceReady, 1);
}

//only the UD3 can say who it is; an event frame from the PC is forwarded to the UD3 like its other frames
TEST(id_from_the_network_is_not_accepted){
    MinFrame frame = minFrame_plain(MIN_ID_EVENT, ID_RESPONSE, 28);
    boot();
    unsigned queued = uart_queuedCount;
    min_poll(COMMS_UDP, frame.data, frame.length);
    CHECK_EQ(deviceReady, 0);
    CHECK_STR(UD3_name, "unknown UD3");
    CHECK_EQ(uart_queuedCount, queued + 1);
    CHECK_EQ(uart_queued[queued].length, frame.length);
    CHECK_MEM(uart_queued[queued].data, frame.data, frame.length);
}

TEST(name_of_16_characters_is_terminated){
    uint8_t response[28];
    memcpy(response, ID_RESPONSE, 28);
    memcpy(&response[12], "0123456789abcdef", 16);
    boot();
    fromUD3(response, 28);
    CHECK_STR(UD3_name, "0123456789abcdef");
}

TEST(frames_for_teslaterm_are_dropped_before_the_id){
    MinFrame transport = minFrame_transport(9, 1, "abc", 3);
    boot();
    unsigned blocks = heap_blocks();
    min_poll(COMMS_UART, transport.data, transport.length);
    CHECK_EQ(heap_blocks(), blocks);
    CHECK_EQ(led_minPackets, 0);
}

//------------------------------------------------------------------------------------------------------------ config.ini
static void startWithConfig(const char * config){
    if(config != NULL) fs_addText("/config.ini", config);
    answerAfter = 20;
    start();
}
#define IP(TEXT) FreeRTOS_inet_addr(TEXT)

TEST(config_static_addresses){
    startWithConfig("[network]\r\ndhcp = false\r\nip = 192.168.1.50 ; comment\r\nnetmask = 255.255.0.0\r\n"
                    "gateway = 192.168.1.1\r\ndns = 8.8.8.8\r\n[com]\r\nbaudrate = 1000000\r\n");
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdFALSE);
    CHECK_EQ(net_ip, IP("192.168.1.50"));
    CHECK_EQ(net_mask, IP("255.255.0.0"));
    CHECK_EQ(net_gateway, IP("192.168.1.1"));
    CHECK_EQ(net_dns, IP("8.8.8.8"));
    CHECK_EQ(uart_baud, 1000000);
    CHECK_EQ(fs_openFiles(), 0);
}

TEST(config_order_and_line_endings_do_not_matter){
    startWithConfig("[com]\nbaudrate=921600\n\n[network]\n# comment\nip=10.1.2.3\ndhcp=false");
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdFALSE);
    CHECK_EQ(net_ip, IP("10.1.2.3"));
    CHECK_EQ(uart_baud, 921600);
}

TEST(config_dhcp_is_on_for_anything_but_false){
    startWithConfig("[network]\r\ndhcp = true\r\nip = 10.1.2.3\r\n");
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdTRUE);
    CHECK_EQ(net_ip, IP("10.1.2.3"));               //the fallback
}

TEST(config_unknown_keys_and_wrong_baudrates_are_ignored){
    startWithConfig("[network]\r\nspeed = 5\r\n[com]\r\nip = 1.2.3.4\r\nbaudrate = -5\r\n[other]\r\nbaudrate = 5\r\n");
    CHECK_EQ(uart_baud, 0);
    CHECK(net_ip != IP("1.2.3.4"));
}

TEST(config_missing_file_uses_dhcp_and_raises_an_alarm){
    NETCFG_setDhcpEnabled(pdFALSE);
    startWithConfig(NULL);
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdTRUE);
    CHECK_EQ(alarmCount("FiberNet: No config file starting default"), 1);
    CHECK_EQ(net_initCount, 1);
}

//a line that can't be read is reported (the alarm's value is its number), the rest of the file counts
TEST(config_wrong_line_does_not_turn_dhcp_on){
    startWithConfig("[network]\r\ndhcp = false\r\nip = 10.1.2.3\r\nthis line has no equals sign\r\nnetmask = 255.0.0.0\r\n");
    CHECK_EQ(net_ip, IP("10.1.2.3"));
    CHECK_EQ(net_mask, IP("255.0.0.0"));
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdFALSE);
    CHECK_EQ(alarmCount("FiberNet: error in config.ini, line"), 1);
    CHECK_EQ(alarmCount("FiberNet: No config file starting default"), 0);
    for(unsigned i = 0; i < uart_queuedCount; i++){
        if(uart_queued[i].data[3] == MIN_ID_ALARM && strstr((char *) &uart_queued[i].data[10], "config.ini")) CHECK_EQ(uart_queued[i].data[6], 4);
    }
}

TEST(config_good_file_raises_no_alarm){
    startWithConfig("[network]\r\ndhcp = false\r\n");
    CHECK_EQ(alarmCount("FiberNet: error in config.ini, line"), 0);
    CHECK_EQ(alarmCount("FiberNet: No config file starting default"), 0);
}

//------------------------------------------------------------------------------------------------------------- boot file
#define HEX_OK      ":0400000001020304F2\r\n"
#define HEX_EOF     ":00000001FF\r\n"
#define HEX_PFM     ":020000041D00DD\r\n"          //following data at 0x1d000000: program flash

static const char * verify(const char * content){
    fs_addText("/fw.hex", content);
    boot();
    const char * line = "verify /fw.hex\r";
    unsigned blocks = heap_blocks();
    TERM_processBuffer((uint8_t *) line, strlen(line), TERM_handle);
    CHECK_EQ(heap_blocks(), blocks + 1);            //the history entry
    CHECK_EQ(fs_openFiles(), 0);
    return uart_text;
}

TEST(verify_accepts_a_good_file){ CHECK_CONTAINS(verify(HEX_PFM HEX_OK HEX_EOF), "\"/fw.hex\" is valid"); }
TEST(verify_rejects_a_wrong_checksum){ CHECK_CONTAINS(verify(HEX_PFM ":0400000001020304F3\r\n" HEX_EOF), "\"/fw.hex\" is invalid"); }
TEST(verify_rejects_addresses_outside_the_flash){ CHECK_CONTAINS(verify(HEX_OK HEX_EOF), "\"/fw.hex\" is invalid"); }
TEST(verify_rejects_other_text){ CHECK_CONTAINS(verify("hello\r\n"), "\"/fw.hex\" is invalid"); }

TEST(verify_reports_a_missing_file){
    boot();
    TERM_processBuffer((uint8_t *) "verify /no.hex\r", 15, TERM_handle);
    CHECK_CONTAINS(uart_text, "\"/no.hex\" could not be found");
}

//names are relative to the terminal's working directory
TEST(verify_in_a_directory){
    fs_addDir("/fw");
    fs_addText("/fw/a.hex", HEX_PFM HEX_OK HEX_EOF);
    boot();
    TERM_processBuffer((uint8_t *) "cd fw\r", 6, TERM_handle);
    TERM_processBuffer((uint8_t *) "verify a.hex b.hex\r", 19, TERM_handle);
    CHECK_CONTAINS(uart_text, "\"/fw/a.hex\" is valid");
    CHECK_CONTAINS(uart_text, "\"/fw/b.hex\" could not be found");
    CHECK_EQ(fs_openFiles(), 0);
}

//an upload that was cut off between two lines. (The SD bootloader's own check, PIC32_SD_BL.X/newmain.c, still accepts it)
TEST(verify_rejects_a_file_without_end_record){
    CHECK_CONTAINS(verify(HEX_PFM HEX_OK), "\"/fw.hex\" is invalid");
}
TEST(verify_rejects_an_empty_file){ CHECK_CONTAINS(verify(""), "\"/fw.hex\" is invalid"); }

//f_gets() returns at most 4 characters less than its buffer
TEST(verify_accepts_records_of_64_bytes){
    char line[200] = ":40000000";
    for(int i = 0; i < 64; i++) strcat(line, "00");
    strcat(line, "C0\r\n");
    char file[400];
    sprintf(file, "%s%s%s", HEX_PFM, line, HEX_EOF);
    CHECK_CONTAINS(verify(file), "\"/fw.hex\" is valid");
}

TEST(getBLState_names_the_exit_code){
    TMR2 = BOOTLOADER_EXIT_UPDATE_COMPLETE;         //the bootloader leaves its exit code in TMR2
    boot();
    TERM_processBuffer((uint8_t *) "getBLState\r", 11, TERM_handle);
    CHECK_CONTAINS(uart_text, "BL_EXITCODE=BOOTLOADER_EXIT_UPDATE_COMPLETE");
    BL_result = 77;
    TERM_processBuffer((uint8_t *) "getBLState\r", 11, TERM_handle);
    CHECK_CONTAINS(uart_text, "BL_EXITCODE=77 (invalid)");
}
