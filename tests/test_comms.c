/*
 * FiberComms.c (with the real min.c): the bridge between Teslaterm (UDP) and the UD3 (UART), the FIND discovery, alarms
 * and events for the UD3, key input of the terminal, and the network commands.
 */
#include <stdio.h>
#include <string.h>
#include "test.h"
#include "min_frame.h"
#include "stub_rtos.h"
#include "stub_net.h"
#include "stub_drivers.h"
#include "FiberComms.h"
#include "FiberTerm.h"
#include "UdpLink.h"
#include "NetConfig.h"
#include "UD3.h"
#include "min.h"
#include "min_id.h"
#include "startup.h"
#include "SerialLink.h"
#include "FreeRTOS_DHCP.h"

//the UD3's identity is read-only for the firmware's other files; the tests set it
extern volatile unsigned deviceReady;
#define UD3_name ((char *) UD3_getName())
#define UD3_sn ((char *) UD3_getSerial())
//the statistics are read-only for the firmware's other files; the tests also set them
#define ConnectionStats (*(ConnStats_t *) UDP_getStats())
extern TERMINAL_HANDLE * TERM_handle;

static const struct freertos_sockaddr CLIENT = {.sin_port = 0x3412, .sin_addr = 0x0a00a8c0};
static unsigned blocksAfterInit;

static void setup(void){
    rtos_schedulerState = taskSCHEDULER_NOT_STARTED;
    heap_fill = 0;                      //COMMS_init() runs right after the reset
    COMMS_init();
    heap_fill = 0xa5;
    rtos_schedulerState = taskSCHEDULER_RUNNING;
    deviceReady = 1;
    uart_clearText();
    uart_queuedCount = 0;
    blocksAfterInit = heap_blocks();
}

//---- what arrives on the UDP socket the next task opens
static struct{ const void * data; int length; } datagrams[16];
static unsigned datagramCount;

static void scriptSocket(Socket_t socket){
    for(unsigned i = 0; i < datagramCount; i++){
        net_receive(socket, datagrams[i].data, datagrams[i].length);
        socket->rx[socket->rxCount - 1].from = CLIENT;
    }
    datagramCount = 0;
}
static void datagram(const void * data, int length){
    datagrams[datagramCount].data = data;
    datagrams[datagramCount++].length = length;
}
static Socket_t runDataHandler(void){
    net_onCreate = scriptSocket;
    task_call(UDP_dataTask, NULL);
    return net_created(net_createdCount() - 1);
}
static void fromUD3(const MinFrame * frame){ min_poll(COMMS_UART, (uint8_t *) frame->data, frame->length); }

static void checkQueued(unsigned index, const MinFrame * frame){
    CHECK(index < uart_queuedCount);
    CHECK_EQ(uart_queued[index].length, frame->length);
    CHECK_MEM(uart_queued[index].data, frame->data, frame->length);
}

//---------------------------------------------------------------------------------------------------- Teslaterm -> UD3
TEST(checkUDPFrame_classifies_packets){
    MinFrame transport = minFrame_transport(20, 5, "abc", 3), plain = minFrame_plain(20, "abc", 3);
    CHECK_EQ(UDP_classifyFrame(transport.data, transport.length), 3);
    CHECK_EQ(UDP_classifyFrame(plain.data, plain.length), MIN_NON_TRANSPORT_FRAME);
    CHECK_EQ(UDP_classifyFrame(transport.data, 9), MIN_FRAME_INVALID);
    CHECK_EQ(UDP_classifyFrame(transport.data, 0), MIN_FRAME_INVALID);
    for(int i = 0; i < 3; i++){
        MinFrame bad = transport;
        bad.data[i] = 0xab;
        CHECK_EQ(UDP_classifyFrame(bad.data, bad.length), MIN_FRAME_INVALID);
    }
}

TEST(udp_transport_frame_goes_to_the_uart_unchanged){
    MinFrame frame = minFrame_transport(20, 5, "abc", 3);
    setup();
    datagram(frame.data, frame.length);
    datagram(frame.data, frame.length);
    Socket_t socket = runDataHandler();
    CHECK_EQ(socket->local.sin_port, FreeRTOS_htons(1337));
    CHECK_EQ(uart_queuedCount, 2);
    checkQueued(0, &frame);
    checkQueued(1, &frame);
    CHECK_EQ(uart_queued[0].freeAfterSend, 1);
    CHECK_EQ(led_ethPackets, 2);
    CHECK_EQ(ConnectionStats.rxPacketsTotal, 2);
    CHECK_EQ(ConnectionStats.rxBytesLast, 2 * frame.length);
    CHECK_EQ(heap_blocks(), blocksAfterInit + 1);       //only the task's receive buffer
}

TEST(udp_plain_frame_is_sent_to_the_uart){
    MinFrame frame = minFrame_plain(MIN_ID_SYNTH, "\xaa\xaa\x01", 3);
    setup();
    datagram(frame.data, frame.length);
    runDataHandler();
    CHECK_EQ(uart_queuedCount, 1);
    checkQueued(0, &frame);
    CHECK_EQ(heap_blocks(), blocksAfterInit + 1);
}

TEST(udp_invalid_packet_is_ignored){
    setup();
    datagram("this is not a MIN frame", 23);
    datagram("\xaa\xaa\xaa", 3);
    runDataHandler();
    CHECK_EQ(uart_queuedCount, 0);
}

//while a .cyacd image is flashed the UART carries the bootloader protocol: nothing may get in between
TEST(udp_nothing_reaches_the_uart_while_flashing){
    MinFrame transport = minFrame_transport(20, 5, "abc", 3), plain = minFrame_plain(20, "abc", 3);
    setup();
    uart_setRawMode(1);
    datagram(transport.data, transport.length);
    datagram(plain.data, plain.length);
    runDataHandler();
    CHECK_EQ(uart_queuedCount, 0);
}

//...and nothing of the Fibernet's own: alarms, events, terminal output
TEST(own_frames_are_dropped_while_flashing){
    setup();
    uart_setRawMode(1);
    COMMS_pushAlarm(ALARM_PRIO_INFO, "Hi", 1);
    COMMS_eventHook(ETH_LINK_UP);
    min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
    CHECK_EQ(rtos_mutexesHeld, 0);
    uart_setRawMode(0);
    COMMS_pushAlarm(ALARM_PRIO_INFO, "Hi", 1);
    CHECK_EQ(uart_queuedCount, 1);
}

//one terminal, two ways in: keys come from the UD3 ("debug fn" there)...
TEST(uart_debug_frame_runs_a_terminal_command){
    MinFrame frame = minFrame_plain(MIN_ID_DEBUG, "testAlarm 2 fire 7\r", 19);
    uint8_t payload[] = {2, 7, 0, 0, 0, 'f', 'i', 'r', 'e', 0};
    MinFrame alarm = minFrame_plain(MIN_ID_ALARM, payload, sizeof(payload));
    setup();
    fromUD3(&frame);
    CHECK_EQ(uart_queuedCount, 0);
    task_run("Term");
    CHECK_EQ(uart_queuedCount, 1);
    checkQueued(0, &alarm);
    CHECK_CONTAINS(uart_text, "Sent alarm: priority 2, text \"fire\", value 7");
}

//...and straight from the PC
TEST(udp_debug_frame_runs_a_terminal_command){
    MinFrame frame = minFrame_plain(MIN_ID_DEBUG, "testAlarm 2 fire 7\r", 19);
    uint8_t payload[] = {2, 7, 0, 0, 0, 'f', 'i', 'r', 'e', 0};
    MinFrame alarm = minFrame_plain(MIN_ID_ALARM, payload, sizeof(payload));
    setup();
    datagram(frame.data, frame.length);
    runDataHandler();
    CHECK_EQ(uart_queuedCount, 0);                      //the keys are not sent on to the UD3
    task_run("Term");
    CHECK_EQ(uart_queuedCount, 1);
    checkQueued(0, &alarm);
    CHECK_CONTAINS(uart_text, "Sent alarm: priority 2, text \"fire\", value 7");
}

//both type into the same line, in the order the frames arrive; the input stream is written under a lock
TEST(keys_from_both_sides_end_up_in_one_line){
    MinFrame first = minFrame_plain(MIN_ID_DEBUG, "testAlarm 2 ", 12), second = minFrame_plain(MIN_ID_DEBUG, "fire 7\r", 7);
    setup();
    unsigned takes = rtos_mutexTakes;
    fromUD3(&first);
    CHECK_EQ(rtos_mutexTakes, takes + 1);
    datagram(second.data, second.length);
    runDataHandler();
    CHECK_EQ(rtos_mutexTakes, takes + 2);
    CHECK_EQ(rtos_mutexesHeld, 0);
    task_run("Term");
    CHECK_CONTAINS(uart_text, "Sent alarm: priority 2, text \"fire\", value 7");
}

//a debug frame without keys, from either side, is ignored (FreeRTOS asserts on a stream write of 0 bytes); the
//terminal works afterwards
TEST(empty_debug_frames_are_ignored){
    MinFrame empty = minFrame_plain(MIN_ID_DEBUG, "", 0), frame = minFrame_plain(MIN_ID_DEBUG, "testAlarm 2 fire 7\r", 19);
    setup();
    datagram(empty.data, empty.length);
    runDataHandler();
    fromUD3(&empty);
    CHECK_EQ(rtos_mutexesHeld, 0);
    CHECK_EQ(FIBER_termGetKey(TERM_handle, 0), 0);      //nothing arrived
    datagram(frame.data, frame.length);
    runDataHandler();
    task_run("Term");
    CHECK_CONTAINS(uart_text, "Sent alarm: priority 2, text \"fire\", value 7");
}

//while the UD3 is flashed the terminal can still be reached from the PC
TEST(udp_keys_arrive_while_flashing){
    MinFrame frame = minFrame_plain(MIN_ID_DEBUG, "x", 1);
    setup();
    uart_setRawMode(1);
    datagram(frame.data, frame.length);
    runDataHandler();
    CHECK_EQ(FIBER_termGetKey(TERM_handle, 100), 'x');
    uart_setRawMode(0);
}

static void memoryIsBack(TickType_t ticks){ heap_failAfter(-1); }

TEST(udp_waits_for_memory_for_the_next_buffer){
    MinFrame frame = minFrame_transport(20, 5, "abc", 3);
    setup();
    datagram(frame.data, frame.length);
    datagram(frame.data, frame.length);
    heap_failAfter(1);                                  //the first buffer
    rtos_onDelay = memoryIsBack;
    runDataHandler();
    CHECK_EQ(uart_queuedCount, 2);
}

//255 bytes of 0xaa: a stuff byte after every second one
TEST(udp_longest_transport_frame_is_forwarded){
    uint8_t payload[255];
    memset(payload, 0xaa, sizeof(payload));
    MinFrame frame = minFrame_transport(20, 5, payload, sizeof(payload));
    CHECK(frame.length > 300 && frame.length <= MIN_FORWARD_BUFFER_SIZE);
    CHECK_EQ(COMMS_UDP_BUFFER_SIZE, MIN_FORWARD_BUFFER_SIZE);
    setup();
    datagram(frame.data, frame.length);
    runDataHandler();
    checkQueued(0, &frame);
}

//---------------------------------------------------------------------------------------------------- UD3 -> Teslaterm
//opens the data socket and makes CLIENT the last client
static Socket_t connectClient(void){
    MinFrame frame = minFrame_transport(1, 0, "x", 1);
    datagram(frame.data, frame.length);
    Socket_t socket = runDataHandler();
    uart_queuedCount = 0;
    blocksAfterInit = heap_blocks();
    return socket;
}

TEST(uart_transport_frame_goes_to_the_last_client_unchanged){
    MinFrame frame = minFrame_transport(9, 0x00aaaa00, "\xaa\xaa\xaaxyz", 6);
    setup();
    Socket_t socket = connectClient();
    fromUD3(&frame);
    CHECK_EQ(socket->sentCount, 1);
    CHECK_EQ(socket->sent[0].length, frame.length);
    CHECK_MEM(socket->tx, frame.data, frame.length);
    CHECK_EQ(socket->sent[0].to.sin_port, CLIENT.sin_port);
    CHECK_EQ(socket->sent[0].to.sin_addr, CLIENT.sin_addr);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(led_minPackets, 1);
    CHECK_EQ(ConnectionStats.txPacketsTotal, 1);
    CHECK_EQ(ConnectionStats.txBytesLast, frame.length);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

TEST(uart_plain_frame_goes_to_the_last_client){
    MinFrame frame = minFrame_plain(MIN_ID_WD, "\x01\x02", 2);
    setup();
    Socket_t socket = connectClient();
    fromUD3(&frame);
    CHECK_EQ(socket->sentCount, 1);
    CHECK_EQ(socket->sent[0].length, frame.length);
    CHECK_MEM(socket->tx, frame.data, frame.length);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

TEST(uart_frames_before_the_first_client_are_dropped){
    MinFrame transport = minFrame_transport(9, 1, "abc", 3), plain = minFrame_plain(MIN_ID_WD, "\x01", 1);
    setup();
    fromUD3(&transport);
    fromUD3(&plain);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
    Socket_t socket = runDataHandler();                 //the socket is open, but nobody has sent anything
    fromUD3(&transport);
    CHECK_EQ(socket->sentCount, 0);
}

//only a host that sends MIN frames becomes the client
static const struct freertos_sockaddr OTHER = {.sin_port = 0x7777, .sin_addr = 0x0b00a8c0};
static MinFrame hello;
static unsigned otherSendsFrame;
static void scriptTwoHosts(Socket_t socket){
    net_receive(socket, hello.data, hello.length);
    socket->rx[socket->rxCount - 1].from = CLIENT;
    if(otherSendsFrame) net_receive(socket, hello.data, hello.length); else net_receive(socket, "hello, is anybody there?", 24);
    socket->rx[socket->rxCount - 1].from = OTHER;
}
static struct freertos_sockaddr clientAfterTwoHosts(unsigned secondIsFrame){
    MinFrame frame = minFrame_transport(9, 1, "abc", 3);
    hello = minFrame_plain(MIN_ID_WD, "\x01", 1);
    otherSendsFrame = secondIsFrame;
    setup();
    net_onCreate = scriptTwoHosts;
    task_call(UDP_dataTask, NULL);
    Socket_t socket = net_created(net_createdCount() - 1);
    CHECK_EQ(socket->rxRead, 2);
    fromUD3(&frame);
    CHECK_EQ(socket->sentCount, 1);
    return socket->sent[0].to;
}

TEST(other_datagrams_do_not_take_the_link_over){
    struct freertos_sockaddr to = clientAfterTwoHosts(0);
    CHECK_EQ(to.sin_port, CLIENT.sin_port);
    CHECK_EQ(to.sin_addr, CLIENT.sin_addr);
}

TEST(last_host_with_a_min_frame_is_the_client){
    struct freertos_sockaddr to = clientAfterTwoHosts(1);
    CHECK_EQ(to.sin_port, OTHER.sin_port);
    CHECK_EQ(to.sin_addr, OTHER.sin_addr);
}

TEST(uart_frames_without_link_are_dropped){
    MinFrame frame = minFrame_transport(9, 1, "abc", 3);
    setup();
    Socket_t socket = connectClient();
    eth_linkUp = 0;
    fromUD3(&frame);
    CHECK_EQ(socket->sentCount, 0);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

//------------------------------------------------------------------------------------------------------- terminal output
//the terminal's text goes to the UD3 and to the PC, as plain debug frames
TEST(text_goes_to_the_ud3_and_to_the_client){
    MinFrame frame = minFrame_plain(MIN_ID_DEBUG, "hello", 5);
    setup();
    Socket_t socket = connectClient();
    COMMS_sendDebugText("hello", 5);
    CHECK_EQ(uart_queuedCount, 1);
    checkQueued(0, &frame);
    CHECK_EQ(socket->sentCount, 1);
    CHECK_EQ(socket->sent[0].length, frame.length);
    CHECK_MEM(socket->tx, frame.data, frame.length);
    CHECK_EQ(socket->sent[0].to.sin_port, CLIENT.sin_port);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

TEST(text_without_a_client_goes_to_the_ud3_only){
    setup();
    Socket_t socket = runDataHandler();                 //the socket is open, but nobody has sent anything
    uart_queuedCount = 0;
    COMMS_sendDebugText("hello", 5);
    CHECK_EQ(uart_queuedCount, 1);
    CHECK_EQ(socket->sentCount, 0);
    eth_linkUp = 0;
    COMMS_sendDebugText("hello", 5);
    CHECK_EQ(socket->sentCount, 0);
    eth_linkUp = 1;
}

//the UART carries the bootloader protocol then
TEST(text_while_flashing_goes_to_the_client_only){
    setup();
    Socket_t socket = connectClient();
    uart_setRawMode(1);
    COMMS_sendDebugText("hello", 5);
    uart_setRawMode(0);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(socket->sentCount, 1);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

TEST(text_longer_than_a_frame_is_split){
    static char text[600];
    memset(text, 'a', sizeof(text));
    MinFrame first = minFrame_plain(MIN_ID_DEBUG, text, 255), last = minFrame_plain(MIN_ID_DEBUG, text, 90);
    setup();
    Socket_t socket = connectClient();
    COMMS_sendDebugText(text, sizeof(text));
    CHECK_EQ(uart_queuedCount, 3);
    checkQueued(0, &first);
    checkQueued(2, &last);
    CHECK_EQ(socket->sentCount, 3);                     //one frame per datagram
    CHECK_EQ(socket->sent[0].length, first.length);
    CHECK_EQ(socket->sent[2].length, last.length);
}

//the IP task raises events too (address assigned), and can't wait for itself
TEST(text_from_the_ip_task_goes_to_the_ud3_only){
    setup();
    Socket_t socket = connectClient();
    net_inIPTask = 1;
    COMMS_sendDebugText("hello", 5);
    net_inIPTask = 0;
    CHECK_EQ(uart_queuedCount, 1);
    CHECK_EQ(socket->sentCount, 0);
}

//a command typed by the PC is answered to the PC (and to the UD3)
TEST(terminal_output_reaches_the_client){
    MinFrame frame = minFrame_plain(MIN_ID_DEBUG, "ifconfig -?\r", 12);
    setup();
    uart_onText = COMMS_sendDebugText;
    datagram(frame.data, frame.length);
    Socket_t socket = runDataHandler();
    task_run("Term");
    uart_onText = NULL;
    CHECK(socket->sentCount > 0);
    CHECK_EQ(socket->sentCount, uart_queuedCount);
    CHECK_MEM(socket->tx, "\xaa\xaa\xaa\x2a", 4);       //plain frames with the debug id
}

//-------------------------------------------------------------------------------------------------- min.c's tx callbacks
TEST(send_takes_and_gives_the_lock){
    setup();
    unsigned takes = rtos_mutexTakes;
    min_send_frame(COMMS_UART, 1, (uint8_t *) "a", 1);
    CHECK_EQ(rtos_mutexTakes, takes + 1);
    CHECK_EQ(rtos_mutexesHeld, 0);
}

TEST(send_before_the_scheduler_runs_does_not_lock){
    setup();
    unsigned takes = rtos_mutexTakes;
    rtos_schedulerState = taskSCHEDULER_NOT_STARTED;
    min_send_frame(COMMS_UART, 1, (uint8_t *) "a", 1);
    CHECK_EQ(rtos_mutexTakes, takes);
    CHECK_EQ(uart_queuedCount, 1);
}

TEST(send_without_memory_drops_the_frame){
    setup();
    heap_failAfter(0);
    min_send_frame(COMMS_UART, 1, (uint8_t *) "a", 1);
    CHECK_EQ(uart_queuedCount, 0);
    CHECK_EQ(rtos_mutexesHeld, 0);
    heap_failAfter(-1);
    min_send_frame(COMMS_UART, 1, (uint8_t *) "a", 1);
    CHECK_EQ(uart_queuedCount, 1);
}

TEST(tx_space_is_the_free_heap_in_16_bit){
    setup();
    heap_setFree(70000);
    CHECK_EQ(min_tx_space(COMMS_UART), 0xffff);
    heap_setFree(1234);
    CHECK_EQ(min_tx_space(COMMS_UART), 1234);
}

//----------------------------------------------------------------------------------------------------------- discovery
static Socket_t runDiscovery(const void * query, int length){
    datagram(query, length);
    net_onCreate = scriptSocket;
    task_call(UDP_discoverTask, NULL);
    return net_created(net_createdCount() - 1);
}

TEST(find_query_is_answered_from_the_data_socket){
    setup();
    net_ip = FreeRTOS_inet_addr("192.168.1.42");
    memcpy(net_mac, "\xde\xad\xbe\xef\x00\x01", 6);
    strcpy(UD3_name, "My coil");
    strcpy(UD3_sn, "1a2b3c4d");
    Socket_t data = runDataHandler();
    unsigned blocks = heap_blocks();
    Socket_t discovery = runDiscovery("FINDReq=1;", 11);        //with its NUL
    CHECK_EQ(discovery->local.sin_port, FreeRTOS_htons(50022));
    CHECK_EQ(discovery->sentCount, 0);
    CHECK_EQ(data->sentCount, 1);
    CHECK_STR(data->tx, "FIND=1;IP=192.168.1.42;HWADDR=de:ad:be:ef:00:01;DeviceName=My coil;SN=1a2b3c4d;deviceType=UD3;FiberTerm=1;UD3State=ok;"
            //the firmware's version (the tests are built with stubs/version_gen.h and stubs/version_time.h)
            "FwVersion=0.8;FwBuild=custom;FwCommit=dd58f81;FwAhead=65;FwDirty=1;HwTarget=PIC32MX270F256B;BuildTime=Dec  5 2026 00:40:12;");
    CHECK_EQ(data->sent[0].to.sin_port, CLIENT.sin_port);
    CHECK_EQ(ConnectionStats.findPacketsTotal, 1);
    CHECK_EQ(heap_blocks(), blocks + 1);
}

//the fields an older Teslaterm knows come first and are unchanged
TEST(find_reports_a_ud3_that_did_not_answer){
    setup();
    deviceReady = 0;
    Socket_t data = runDataHandler();
    runDiscovery("FINDReq=1;", 11);
    CHECK_CONTAINS(data->tx, "DeviceName=unknown UD3;SN=0;deviceType=UD3;FiberTerm=1;UD3State=waiting;");
}

//the monitor's own ID requests: their answers are not sent on to the PC, other event frames of the UD3 are
static unsigned monitorRounds;
static void stopMonitor(TickType_t ticks){ if(--monitorRounds == 0) task_stop(); }
TEST(answers_to_the_monitors_id_requests_stay_here){
    static const uint8_t ID_RESPONSE[28] = {1, 1};
    MinFrame answer = minFrame_plain(MIN_ID_EVENT, ID_RESPONSE, sizeof(ID_RESPONSE));
    setup();
    Socket_t socket = connectClient();
    fromUD3(&answer);                               //nobody here asked: forwarded
    CHECK_EQ(socket->sentCount, 1);
    monitorRounds = 6;                              //3 s of silence: it asks
    rtos_onDelay = stopMonitor;
    task_call(UD3_monitorTask, NULL);
    rtos_onDelay = NULL;
    CHECK(uart_queuedCount > 0);
    fromUD3(&answer);
    CHECK_EQ(socket->sentCount, 1);
    fromUD3(&answer);
    CHECK_EQ(socket->sentCount, 2);
}

TEST(find_other_packets_are_ignored){
    setup();
    Socket_t data = runDataHandler();
    runDiscovery("FINDReq=1;", 10);                             //without the NUL
    runDiscovery("FINDReq=2;", 11);
    runDiscovery("FINDReq=1;\0\0", 12);
    runDiscovery("FINDReq=1;\0 and much more than the receive buffer takes", 60);
    CHECK_EQ(data->sentCount, 0);
}

//----------------------------------------------------------------------------------------------------- alarms and events
TEST(alarm_layout){
    uint8_t payload[] = {ALARM_PRIO_WARN, 0x78, 0x56, 0x34, 0x12, 'H', 'i', 0};
    MinFrame frame = minFrame_plain(MIN_ID_ALARM, payload, sizeof(payload));
    setup();
    COMMS_pushAlarm(ALARM_PRIO_WARN, "Hi", 0x12345678);
    checkQueued(0, &frame);
    CHECK_EQ(heap_blocks(), blocksAfterInit);
}

TEST(alarm_text_is_cut_to_one_frame){
    char text[400];
    uint8_t payload[255] = {ALARM_PRIO_ALARM, 0x00, 0x00, 0x00, 0x80};
    memset(text, 'x', sizeof(text));
    text[399] = 0;
    memset(&payload[5], 'x', 249);                              //249 characters and the NUL
    MinFrame frame = minFrame_plain(MIN_ID_ALARM, payload, sizeof(payload));
    setup();
    COMMS_pushAlarm(ALARM_PRIO_ALARM, text, ALARM_NO_VALUE);
    checkQueued(0, &frame);
}

//the UD3 reads the event number from the first byte
TEST(event_is_sent_to_the_ud3){
    MinFrame frame = minFrame_plain(MIN_ID_EVENT, "\x04\x00\x00\x00", 4);
    setup();
    COMMS_eventHook(ETH_LINK_UP);
    CHECK_EQ(uart_queuedCount, 1);
    checkQueued(0, &frame);
    CHECK_CONTAINS(uart_text, "link up");
}

TEST(event_dhcp_success_raises_an_alarm_with_the_address){
    setup();
    net_ip = FreeRTOS_inet_addr("10.0.0.7");
    COMMS_eventHook(ETH_DHCP_SUCCESS);
    CHECK_EQ(uart_queuedCount, 2);
    CHECK_STR((char *) &uart_queued[1].data[10], "DHCP Successful (IP=10.0.0.7)");
    NETCFG_setDhcpEnabled(pdFALSE);
    COMMS_eventHook(ETH_DHCP_SUCCESS);
    CHECK_STR((char *) &uart_queued[3].data[10], "IP Successful (IP=10.0.0.7)");
}

//----------------------------------------------------------------------------------------- keys for interactive commands
static uint16_t key(const char * input){
    FIBER_termFeed((const uint8_t *) input, strlen(input));
    return FIBER_termGetKey(TERM_handle, 100);
}

TEST(keys_are_decoded){
    static const struct{ const char * input; uint16_t key; } KEYS[] = {
        {"q", 'q'}, {"\x03", CTRL_C}, {"\x1b", 0x1b},
        {"\x1b[A", _VT100_CURSOR_UP}, {"\x1b[B", _VT100_CURSOR_DOWN},
        {"\x1b[C", _VT100_CURSOR_FORWARD}, {"\x1b[D", _VT100_CURSOR_BACK},
        {"\x1b[H", _VT100_KEY_POS1}, {"\x1bOH", _VT100_KEY_POS1}, {"\x1b[1~", _VT100_KEY_POS1}, {"\x1b[7~", _VT100_KEY_POS1},
        {"\x1b[F", _VT100_KEY_END}, {"\x1bOF", _VT100_KEY_END}, {"\x1b[4~", _VT100_KEY_END}, {"\x1b[8~", _VT100_KEY_END},
        {"\x1b[2~", _VT100_KEY_INS}, {"\x1b[3~", _VT100_KEY_DEL}, {"\x1b[5~", _VT100_KEY_PAGE_UP}, {"\x1b[6~", _VT100_KEY_PAGE_DOWN},
        {"\x1b[Z", _VT100_BACKWARDS_TAB}, {"\x1b[1;5A", _VT100_CURSOR_UP},
        {"\x1bx", _VT100_INVALID}, {"\x1b[9~", _VT100_INVALID}, {"\x1b[", _VT100_INVALID}, {"\x1b[X", _VT100_INVALID},
    };
    setup();
    for(unsigned i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++){
        uint16_t got = key(KEYS[i].input);
        if(got != KEYS[i].key) FAIL("key %u is 0x%04x, expected 0x%04x", i, got, KEYS[i].key);
    }
}

TEST(keys_are_read_one_at_a_time){
    setup();
    CHECK_EQ(key("a\x1b[Ab"), 'a');
    CHECK_EQ(key(""), _VT100_CURSOR_UP);
    CHECK_EQ(key(""), 'b');
    TickType_t start = rtos_ticks;
    CHECK_EQ(key(""), 0);
    CHECK_EQ(rtos_ticks - start, 100);
}

TEST(keys_of_another_terminal_are_ctrl_c){
    TERMINAL_HANDLE other;
    setup();
    CHECK_EQ(FIBER_termGetKey(&other, 100), CTRL_C);
}

//------------------------------------------------------------------------------------------------------------ commands
static void command(const char * line){
    TERM_processBuffer((uint8_t *) line, strlen(line), TERM_handle);
    TERM_processBuffer((uint8_t *) "\r", 1, TERM_handle);
}

TEST(testAlarm_arguments){
    setup();
    command("testAlarm 1 \"two words\"");
    CHECK_EQ(uart_queuedCount, 1);
    CHECK_MEM(uart_queued[0].data + 5, "\x01\x00\x00\x00\x80two words", 15);
    CHECK_CONTAINS(uart_text, "(no value)");
    command("testAlarm 1");
    CHECK_EQ(uart_queuedCount, 1);
    CHECK_CONTAINS(uart_text, "Task returned with error code 0");
}

TEST(ifconfig_sets_the_static_configuration){
    setup();
    command("ifconfig eth0 192.168.1.5 netmask 255.255.255.0 gw 192.168.1.1");
    CHECK_EQ(net_ip, FreeRTOS_inet_addr("192.168.1.5"));
    CHECK_EQ(net_mask, FreeRTOS_inet_addr("255.255.255.0"));
    CHECK_EQ(net_gateway, FreeRTOS_inet_addr("192.168.1.1"));
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdFALSE);
    CHECK_EQ(xApplicationDHCPHook(eDHCPPhasePreDiscover, 0), eDHCPStopNoChanges);
    CHECK_CONTAINS(uart_text, "inet addr: 192.168.1.5 Mask: 255.255.255.0");
}

TEST(ifconfig_dhcp){
    setup();
    NETCFG_setDhcpEnabled(pdFALSE);
    command("ifconfig dhcp");
    CHECK_EQ(NETCFG_isDhcpEnabled(), pdTRUE);
    CHECK_EQ(net_dhcpRestarts, 1);
    CHECK_EQ(xApplicationDHCPHook(eDHCPPhasePreDiscover, 0), eDHCPContinue);
    CHECK_EQ(xApplicationDHCPHook(eDHCPPhasePreRequest, 0), eDHCPContinue);
}

TEST(ifconfig_wrong_arguments_show_the_help){
    setup();
    net_ip = 5;
    command("ifconfig eth0 192.168.1.500");
    command("ifconfig eth0");
    CHECK_EQ(net_ip, 5);
    CHECK_CONTAINS(uart_text, "netmask [netmask]");
}

//---------------------------------------------------------------------------------------------------------- statistics
static unsigned rounds, packetsPerRound;
static void traffic(TickType_t ticks){
    CHECK_EQ(ticks, 500);
    if(--rounds == 0) task_stop();
    ConnectionStats.rxPacketsTotal += packetsPerRound;
    ConnectionStats.rxBytesLast += 10 * packetsPerRound;
}
static void runStats(unsigned packets, unsigned count){
    packetsPerRound = packets;
    rounds = count;
    rtos_onDelay = traffic;
    task_call(UDP_statsTask, NULL);
}

TEST(stats_rates_are_per_second){
    setup();
    runStats(50, 2);                                            //50 packets in 500 ms
    CHECK_EQ(ConnectionStats.rxPacketRateLast, 100);
    CHECK_EQ(ConnectionStats.rxDataRateLast, 1000);
    CHECK_EQ(ConnectionStats.rxPacketRateAVG, 10);
    CHECK_EQ(ConnectionStats.rxDataRateAVG, 30);
}

TEST(stats_average_reaches_a_constant_rate){
    setup();
    runStats(4, 1000);
    CHECK_EQ(ConnectionStats.rxPacketRateLast, 8);
    CHECK_EQ(ConnectionStats.rxPacketRateAVG, 8);
    CHECK_EQ(ConnectionStats.rxDataRateLast, 80);
    CHECK_EQ(ConnectionStats.rxDataRateAVG, 80);
}

TEST(stats_average_goes_back_to_zero){
    setup();
    runStats(500, 1000);
    CHECK_EQ(ConnectionStats.rxPacketRateAVG, 1000);
    CHECK_EQ(ConnectionStats.rxDataRateAVG, 10000);
    runStats(0, 2000);
    CHECK_EQ(ConnectionStats.rxPacketRateAVG, 0);
    CHECK_EQ(ConnectionStats.rxDataRateAVG, 0);
}

//------------------------------------------------------------------------------------------------------------ linkstat
//the alarm of a frame from the UD3 with a wrong end byte says where it came from and what arrived
TEST(reception_error_alarm_names_the_uart){
    MinFrame frame = minFrame_transport(20, 5, "abc", 3);
    setup();
    frame.data[frame.length - 1] = 0x00;
    fromUD3(&frame);
    CHECK_EQ(uart_queuedCount, 1);                      //the alarm, on its way to the UD3
    //level 1 (warning), value: link 1 (UART), transport frame, id 0x94, length 3, byte 0x00
    CHECK_EQ(uart_queued[0].data[3], MIN_ID_ALARM);
    CHECK_MEM(&uart_queued[0].data[5], "\x01\x00\x03\x94\x11Min frame reception error", 5 + 25);
    CHECK_EQ(COMMS_UART->rx_stats.end_byte_errors, 1);
    CHECK_EQ(COMMS_UDP->rx_stats.end_byte_errors, 0);
}

TEST(linkstat_shows_the_counters){
    MinFrame frame = minFrame_transport(20, 5, "abc", 3), plain = minFrame_plain(MIN_ID_DEBUG, "x", 1);
    setup();
    memset(&uart_stats, 0, sizeof(uart_stats));
    uart_stats.rxBytes = 1234; uart_stats.rxOverruns = 2; uart_stats.rxFramingErrors = 3; uart_stats.rxDmaErrors = 4; uart_stats.rxMaxPending = 77;
    uart_stats.txBuffers = 50; uart_stats.txTimeouts = 5; uart_stats.txQueueFull = 6; uart_stats.txNoMemory = 7;
    uart_rxDmaPriority = 3;
    
    //from the UD3: two good frames, one with a wrong end byte. The PC is there for the first only
    datagram(plain.data, plain.length);
    runDataHandler();
    fromUD3(&frame);
    net_sendRefused = 1;
    fromUD3(&frame);
    net_sendRefused = 0;
    frame.data[frame.length - 1] = 0x00;
    fromUD3(&frame);
    
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "MIN from UD3: frames 2, end byte errors 1, checksum errors 0, stuffing errors 0, cut frames 0, too long 0, no buffer 0\r\n");
    CHECK_CONTAINS(uart_text, "MIN from PC:  frames 1, end byte errors 0,");
    CHECK_CONTAINS(uart_text, "UART receive: bytes 1234, overruns 2, framing errors 3, DMA errors 4, most bytes waiting 77, DMA priority 3\r\n");
    CHECK_CONTAINS(uart_text, "UART send:    buffers 50, timeouts 5, dropped (queue full) 6, dropped (no memory) 7\r\n");
    CHECK_CONTAINS(uart_text, "refused by the IP stack 1, dropped (no client yet) 0, dropped (no link) 0\r\n");
    CHECK_CONTAINS(uart_text, "Heap:         free ");
}

//the SD card's line: state, counters, and the last error in words
TEST(linkstat_shows_the_sd_card){
    setup();
    PORTAbits.RA0 = 1;                                  //no card in the slot (the FS task doesn't run here)
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "SD card:      no card, mounted 0 times, lost 0 times; read errors 0, write errors 0, recovered 0, not recovered 0, SPI overflows 0\r\n");
    CHECK(strstr(uart_text, "SD last error") == NULL);
    
    sd_diag.readErrors = 1; sd_diag.writeErrors = 3; sd_diag.recoveries = 2; sd_diag.recoveriesFailed = 1; sd_diag.spiOverflows = 4;
    sd_diag.lastWasWrite = 1; sd_diag.lastStage = 1; sd_diag.lastCommand = 25; sd_diag.lastValue = 0; sd_diag.lastSector = 8200;
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "read errors 1, write errors 3, recovered 2, not recovered 1, SPI overflows 4\r\n");
    CHECK_CONTAINS(uart_text, "SD last error: writing sector 8200, command 25: the card stayed busy (answer 0x00)\r\n");
    
    sd_diag.lastWasWrite = 0; sd_diag.lastStage = 2; sd_diag.lastCommand = 17; sd_diag.lastValue = 5; sd_diag.lastSector = 0;
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "SD last error: reading sector 0, command 17: the card refused the command (answer 0x05)\r\n");
    
    //a driver without the counters (the library as committed)
    sd_hasDiag = 0;
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "SD card:      no card, mounted 0 times, lost 0 times (this driver has no error counters)\r\n");
}

//After a connect that got no answer the counters say how far the PC's frames came and where the UD3's frames went
TEST(linkstat_shows_what_happened_to_the_datagrams){
    MinFrame fromCoil = minFrame_transport(20, 5, "abc", 3), plain = minFrame_plain(MIN_ID_DEBUG, "x", 1);
    setup();
    memset(&eth_stats, 0, sizeof(eth_stats));
    eth_stats.rxFrames = 11; eth_stats.rxErrorFrames = 12; eth_stats.rxNoBuffer = 13; eth_stats.rxNotForUs = 14;
    eth_stats.rxQueueFull = 15; eth_stats.txFrames = 16; eth_stats.txFailed = 17;
    UdpDiag_t before, after;
    UDP_getDiag(&before);
    uint32_t datagramsBefore = ConnectionStats.rxPacketsTotal;
    
    //nobody has sent a MIN frame yet: the UD3's frame has nowhere to go
    CHECK_EQ(before.haveClient, 0);
    fromUD3(&fromCoil);
    command("linkstat");
    CHECK_CONTAINS(uart_text, "UDP client:   none yet port 0, changes ");
    CHECK_CONTAINS(uart_text, "Ethernet:     received 11, damaged 12, no buffer 13, not for us 14, IP queue full 15, sent 16, not sent 17\r\n");
    
    //something that is no MIN frame doesn't make its sender the client; a MIN frame does, once per address and port
    datagram("hello", 5);
    datagram(plain.data, plain.length);
    datagram(plain.data, plain.length);
    runDataHandler();
    eth_linkUp = 0;
    fromUD3(&fromCoil);
    eth_linkUp = 1;
    UDP_getDiag(&after);
    CHECK_EQ(after.txNoClient - before.txNoClient, 1);
    CHECK_EQ(after.txNoLink - before.txNoLink, 1);
    CHECK_EQ(after.rxNotMin - before.rxNotMin, 1);
    CHECK_EQ(after.clientChanges - before.clientChanges, 1);
    CHECK_EQ(after.haveClient, 1);
    CHECK_EQ(ConnectionStats.rxPacketsTotal - datagramsBefore, 3);
    
    uart_clearText();
    command("linkstat");
    CHECK_CONTAINS(uart_text, "UDP receive:  datagrams ");
    CHECK_CONTAINS(uart_text, ", FIND questions ");
    CHECK(strstr(uart_text, "UDP client:   none yet") == NULL);
    CHECK_CONTAINS(uart_text, " port ");
}

//the time since the UD3's last frame: a frame that arrived after the clock was read is "just now"
TEST(a_frame_newer_than_the_monitors_clock_is_not_silence){
    CHECK_EQ(UD3_ticksSince(5000, 3000), 2000);
    CHECK_EQ(UD3_ticksSince(5000, 5000), 0);
    CHECK_EQ(UD3_ticksSince(5000, 5001), 0);
    //the tick counter wrapping around is still an age
    CHECK_EQ(UD3_ticksSince(10, 0xfffffff0u), 26);
}

TEST(linkstat_sets_the_receive_priority){
    setup();
    uart_rxDmaPriority = 3;
    command("linkstat rxprio 1");
    CHECK_EQ(uart_rxDmaPriority, 1);
    CHECK_CONTAINS(uart_text, "DMA priority 1");
    uart_clearText();
    command("linkstat rxprio 4");
    command("linkstat nonsense");
    CHECK_EQ(uart_rxDmaPriority, 1);
    CHECK_CONTAINS(uart_text, "Usage:");
    uart_rxDmaPriority = 3;
}

//------------------------------------------------------------------------------------------------------------- version
//every field of the discovery reply is "key=value;": no value has a ';' or '=' in it, and Teslaterm finds each key once
TEST(find_reply_fields_are_well_formed){
    static const char * const KEYS[] = {"FIND", "IP", "HWADDR", "DeviceName", "SN", "deviceType", "FiberTerm", "UD3State",
            "FwVersion", "FwBuild", "FwCommit", "FwAhead", "FwDirty", "HwTarget", "BuildTime"};
    setup();
    strcpy(UD3_name, "0123456789abcdef");               //the longest name and serial number
    strcpy(UD3_sn, "ffffffff");
    net_ip = FreeRTOS_inet_addr("255.255.255.255");
    Socket_t data = runDataHandler();
    runDiscovery("FINDReq=1;", 11);
    CHECK_EQ(data->sentCount, 1);
    CHECK(data->sent[0].length < FIND_MAX_RESPONSE_SIZE);
    CHECK_EQ(data->sent[0].length, strlen((char *) data->tx));
    
    char reply[FIND_MAX_RESPONSE_SIZE];
    strcpy(reply, (char *) data->tx);
    CHECK_EQ(reply[strlen(reply) - 1], ';');
    unsigned count = 0;
    for(char * field = strtok(reply, ";"); field != NULL; field = strtok(NULL, ";")){
        char * equals = strchr(field, '=');
        CHECK(equals != NULL);
        CHECK(strchr(equals + 1, '=') == NULL);
        CHECK(count < sizeof(KEYS) / sizeof(KEYS[0]));
        CHECK_EQ(strlen(KEYS[count]), (size_t) (equals - field));
        CHECK_EQ(strncmp(field, KEYS[count], equals - field), 0);
        CHECK(equals[1] != 0);
        count++;
    }
    CHECK_EQ(count, sizeof(KEYS) / sizeof(KEYS[0]));
}

TEST(version_command){
    setup();
    memcpy(net_mac, "\xde\xad\xbe\xef\x00\x01", 6);
    strcpy(UD3_sn, "1a2b3c4d");
    command("version");
    CHECK_CONTAINS(uart_text, "Fibernet firmware custom, based on 0.8 (+65, dd58f81, modified)\r\n"
            "Built Dec  5 2026 00:40:12\r\n"
            "Hardware: PIC32MX270F256B, MAC de:ad:be:ef:00:01, SN 1a2b3c4d\r\n");
    uart_clearText();
    command("version now");
    CHECK_CONTAINS(uart_text, "Usage:");
}

//the start screen names the firmware below the logo
TEST(start_screen_names_the_firmware){
    setup();
    uart_clearText();
    FIBER_printBanner(TERM_handle);
    CHECK_CONTAINS(uart_text, ">*\x1b[0m\r\n  Fibernet firmware custom, based on 0.8 (+65, dd58f81, modified)\r\n");
}
