/*
 * min.c: MIN framing between the Fibernet, the UD3 (UART) and Teslaterm (UDP).
 * The expected frames were calculated independently of the firmware (Python: zlib.crc32 and the MIN stuffing rule).
 */
#include <string.h>
#include "test.h"
#include "stub_rtos.h"
#include "min.h"

//what min.c needs from FiberComms.c, recorded here
struct min_context * COMMS_UART;
struct min_context * COMMS_UDP;
static struct min_context ctx;

static uint8_t tx[4][600];
static unsigned txLength[4], txReserved[4], txCount, txSpace = 10000, locks, unlocks;

static struct{ uint8_t id; uint8_t data[600]; uint16_t length; void * port; } rx[8];
static unsigned rxCount, alarms;
static int32_t alarmValue;

void min_tx_start(void * port, uint16_t length){ CHECK_EQ(locks, unlocks + 1); txReserved[txCount] = length; txLength[txCount] = 0; }
void min_tx_byte(void * port, uint8_t byte){ CHECK(txLength[txCount] < sizeof(tx[0])); tx[txCount][txLength[txCount]++] = byte; }
void min_tx_finished(void * port){ txCount++; }
uint16_t min_tx_space(void * port){ return txSpace; }
void min_tx_lock(void * port){ locks++; }
void min_tx_unlock(void * port){ unlocks++; }
void COMMS_pushAlarm(uint8_t level, char * message, int32_t value){ alarms++; alarmValue = value; }

void min_application_handler(uint8_t id, uint8_t * payload, uint16_t length, void * port){
    CHECK(rxCount < 8);
    rx[rxCount].id = id;
    rx[rxCount].length = length;
    rx[rxCount].port = port;
    memcpy(rx[rxCount++].data, payload, length);
    if(id == 0xff) vPortFree(payload);          //a forwarded frame belongs to the handler
}

static void setup(void){
    memset(&ctx, 0, sizeof(ctx));
    min_init_context(&ctx, &ctx);
}
static void feed(const void * data, uint32_t length){ min_poll(&ctx, (uint8_t *) data, length); }

//id 10, "hello"
static const uint8_t HELLO[] = {0xaa,0xaa,0xaa,0x0a,0x05,'h','e','l','l','o',0x99,0xe3,0x40,0x18,0x55};
//id 1, no payload
static const uint8_t EMPTY[] = {0xaa,0xaa,0xaa,0x01,0x00,0x58,0xc2,0x23,0xbe,0x55};
//id 2, aa aa aa 55: a stuff byte 55 follows every second aa
static const uint8_t STUFFED[] = {0xaa,0xaa,0xaa,0x02,0x04,0xaa,0xaa,0x55,0xaa,0x55,0xb0,0x5a,0x76,0xa7,0x55};
//transport frame: id 0x80|20, sequence 00000007, "abc"
static const uint8_t TRANSPORT[] = {0xaa,0xaa,0xaa,0x94,0x00,0x00,0x00,0x07,0x03,'a','b','c',0x1b,0x80,0xec,0xb2,0x55};
//transport frame whose sequence number and payload need stuff bytes: sequence 00aaaa01, payload aa aa
static const uint8_t TRANSPORT_STUFFED[] = {0xaa,0xaa,0xaa,0x94,0x00,0xaa,0xaa,0x55,0x01,0x02,0xaa,0xaa,0x55,0x95,0x2b,0x7d,0x43,0x55};

//------------------------------------------------------------------------------------------------------------- sending
TEST(send_plain_frame){
    setup();
    min_send_frame(&ctx, 10, (uint8_t *) "hello", 5);
    CHECK_EQ(txCount, 1);
    CHECK_EQ(txLength[0], sizeof(HELLO));
    CHECK_MEM(tx[0], HELLO, sizeof(HELLO));
}

TEST(send_empty_frame){
    setup();
    min_send_frame(&ctx, 1, NULL, 0);
    CHECK_EQ(txLength[0], sizeof(EMPTY));
    CHECK_MEM(tx[0], EMPTY, sizeof(EMPTY));
}

TEST(send_inserts_stuff_bytes){
    setup();
    min_send_frame(&ctx, 2, (uint8_t *) "\xaa\xaa\xaa\x55", 4);
    CHECK_EQ(txLength[0], sizeof(STUFFED));
    CHECK_MEM(tx[0], STUFFED, sizeof(STUFFED));
}

TEST(send_clears_the_transport_bits_of_the_id){
    setup();
    min_send_frame(&ctx, 0x80 | 10, (uint8_t *) "hello", 5);
    CHECK_MEM(tx[0], HELLO, sizeof(HELLO));
}

//the tx buffer is allocated with the length given to min_tx_start(): the worst case (all aa) has to fit
TEST(send_reserves_enough_for_the_worst_case){
    uint8_t payload[255];
    memset(payload, 0xaa, sizeof(payload));
    setup();
    for(unsigned length = 0; length <= 255; length++){
        txCount = 0;
        min_send_frame(&ctx, 42, payload, length);
        CHECK(txLength[0] <= txReserved[0]);
    }
}

TEST(send_drops_the_frame_without_space_and_unlocks){
    setup();
    txSpace = 15;                               //"hello" needs 16
    min_send_frame(&ctx, 10, (uint8_t *) "hello", 5);
    CHECK_EQ(txCount, 0);
    CHECK_EQ(locks, 1);
    CHECK_EQ(unlocks, 1);
    txSpace = 16;
    min_send_frame(&ctx, 10, (uint8_t *) "hello", 5);
    CHECK_EQ(txCount, 1);
}

//----------------------------------------------------------------------------------------------------------- receiving
TEST(receive_plain_frame){
    setup();
    feed(HELLO, sizeof(HELLO));
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].id, 10);
    CHECK_EQ(rx[0].length, 5);
    CHECK_MEM(rx[0].data, "hello", 5);
    CHECK(rx[0].port == &ctx);
}

TEST(receive_byte_by_byte){
    setup();
    for(unsigned i = 0; i < sizeof(HELLO); i++){
        CHECK_EQ(rxCount, 0);
        feed(&HELLO[i], 1);
    }
    CHECK_EQ(rxCount, 1);
}

TEST(receive_empty_frame){
    setup();
    feed(EMPTY, sizeof(EMPTY));
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].id, 1);
    CHECK_EQ(rx[0].length, 0);
}

TEST(receive_removes_stuff_bytes){
    setup();
    feed(STUFFED, sizeof(STUFFED));
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].length, 4);
    CHECK_MEM(rx[0].data, "\xaa\xaa\xaa\x55", 4);
}

TEST(receive_two_frames_with_noise_between){
    setup();
    feed("\x12\x55\xaa\x34", 4);
    feed(HELLO, sizeof(HELLO));
    feed("\x55\xaa\xaa\x34", 4);
    feed(EMPTY, sizeof(EMPTY));
    CHECK_EQ(rxCount, 2);
    CHECK_EQ(rx[1].id, 1);
}

TEST(receive_drops_a_wrong_checksum){
    uint8_t bad[sizeof(HELLO)];
    memcpy(bad, HELLO, sizeof(bad));
    bad[6] ^= 1;
    setup();
    feed(bad, sizeof(bad));
    CHECK_EQ(rxCount, 0);
    feed(HELLO, sizeof(HELLO));
    CHECK_EQ(rxCount, 1);
}

TEST(receive_wrong_end_byte_raises_an_alarm){
    uint8_t bad[sizeof(HELLO)];
    memcpy(bad, HELLO, sizeof(bad));
    bad[sizeof(bad) - 1] = 0x54;
    setup();
    feed(bad, sizeof(bad));
    CHECK_EQ(rxCount, 0);
    CHECK_EQ(alarms, 1);
    //the value: from the PC's side (this context is not COMMS_UART), a plain frame, id 0x0a, length 5, 0x54 arrived
    CHECK_EQ(alarmValue, 0x220a0554);
    CHECK_EQ(ctx.rx_stats.end_byte_errors, 1);
    CHECK_EQ(ctx.rx_stats.frames, 0);
}

//A transport frame is counted by its length byte and its checksum is not checked here. If a byte is lost on the way
//the first byte of the next header ends up where the end byte should be: that is the alarm, and its value says so.
//The frame after it is still received (the header is found wherever three aa follow each other)
TEST(lost_byte_in_a_transport_frame_shows_in_the_alarm_value){
    uint8_t cut[sizeof(TRANSPORT) - 1 + sizeof(HELLO)];
    memcpy(cut, TRANSPORT, 10);
    memcpy(&cut[10], &TRANSPORT[11], sizeof(TRANSPORT) - 11);       //without the 'b'
    memcpy(&cut[sizeof(TRANSPORT) - 1], HELLO, sizeof(HELLO));
    setup();
    COMMS_UART = &ctx;
    feed(cut, sizeof(cut));
    COMMS_UART = NULL;
    CHECK_EQ(alarms, 1);
    //from the UD3's side, a transport frame, id 0x94, length 3, 0xaa arrived
    CHECK_EQ(alarmValue, 0x119403aa);
    CHECK_EQ(ctx.rx_stats.end_byte_errors, 1);
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].id, 10);
}

//an extra byte: the last checksum byte ends up where the end byte should be
TEST(extra_byte_in_a_transport_frame_shows_in_the_alarm_value){
    uint8_t extra[sizeof(TRANSPORT) + 1];
    memcpy(extra, TRANSPORT, 10);
    extra[10] = 0;
    memcpy(&extra[11], &TRANSPORT[10], sizeof(TRANSPORT) - 10);
    setup();
    feed(extra, sizeof(extra));
    CHECK_EQ(alarms, 1);
    CHECK_EQ(alarmValue, 0x219403b2);
    CHECK_EQ(rxCount, 0);
}

TEST(receive_counts_what_it_drops){
    uint8_t bad[sizeof(HELLO)];
    setup();
    feed(HELLO, sizeof(HELLO));
    feed(TRANSPORT, sizeof(TRANSPORT));
    CHECK_EQ(ctx.rx_stats.frames, 2);
    
    memcpy(bad, HELLO, sizeof(bad));
    bad[6] ^= 1;
    feed(bad, sizeof(bad));
    CHECK_EQ(ctx.rx_stats.checksum_errors, 1);
    
    feed(HELLO, 8);                             //cut off in the payload, the next header comes too early
    feed(HELLO, sizeof(HELLO));
    CHECK_EQ(ctx.rx_stats.cut_frames, 1);
    
    feed("\xaa\xaa\xaa\x02\x04\xaa\xaa\x00", 8);  //two aa in the payload without the stuff byte after them
    CHECK_EQ(ctx.rx_stats.stuff_errors, 1);
    feed("\xaa\xaa\x00", 3);                     //the same between frames is just noise
    CHECK_EQ(ctx.rx_stats.stuff_errors, 1);
    
    CHECK_EQ(ctx.rx_stats.frames, 3);
    CHECK_EQ(ctx.rx_stats.end_byte_errors, 0);
    CHECK_EQ(ctx.rx_stats.too_long, 0);
    CHECK_EQ(ctx.rx_stats.no_buffer, 0);
    CHECK_EQ(alarms, 0);
}

TEST(receive_resynchronises_on_a_new_header){
    setup();
    feed(HELLO, 8);                             //cut off in the payload
    feed(HELLO, sizeof(HELLO));
    CHECK_EQ(rxCount, 1);
    CHECK_MEM(rx[0].data, "hello", 5);
}

//every length and a payload with many aa: whatever is sent is received again
TEST(send_and_receive_all_lengths){
    uint8_t payload[255];
    for(unsigned i = 0; i < sizeof(payload); i++) payload[i] = (i % 7 < 4) ? 0xaa : (i % 7 == 4) ? 0x55 : i;
    setup();
    for(unsigned length = 0; length <= 255; length++){
        txCount = rxCount = 0;
        min_send_frame(&ctx, length & 0x3f, payload, length);
        feed(tx[0], txLength[0]);
        CHECK_EQ(rxCount, 1);
        CHECK_EQ(rx[0].id, length & 0x3f);
        CHECK_EQ(rx[0].length, length);
        CHECK_MEM(rx[0].data, payload, length);
    }
}

//--------------------------------------------------------------------------------------- forwarding of transport frames
TEST(forward_transport_frame_unchanged){
    setup();
    feed(TRANSPORT, sizeof(TRANSPORT));
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].id, 0xff);
    CHECK_EQ(rx[0].length, sizeof(TRANSPORT));
    CHECK_MEM(rx[0].data, TRANSPORT, sizeof(TRANSPORT));
}

TEST(forward_keeps_stuff_bytes){
    setup();
    feed(TRANSPORT_STUFFED, sizeof(TRANSPORT_STUFFED));
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].length, sizeof(TRANSPORT_STUFFED));
    CHECK_MEM(rx[0].data, TRANSPORT_STUFFED, sizeof(TRANSPORT_STUFFED));
}

//the receiver of the frame checks it, the Fibernet doesn't
TEST(forward_does_not_check_the_checksum){
    uint8_t bad[sizeof(TRANSPORT)];
    memcpy(bad, TRANSPORT, sizeof(bad));
    bad[10] ^= 1;
    setup();
    feed(bad, sizeof(bad));
    CHECK_EQ(rxCount, 1);
    CHECK_MEM(rx[0].data, bad, sizeof(bad));
}

TEST(forward_hands_the_buffer_over_and_gets_a_new_one){
    setup();
    unsigned blocks = heap_blocks();
    for(int i = 0; i < 5; i++) feed(TRANSPORT, sizeof(TRANSPORT));
    CHECK_EQ(rxCount, 5);
    CHECK_EQ(heap_blocks(), blocks);
}

TEST(forward_longest_frame){
    uint8_t frame[600];
    //worst case of stuffing: id, sequence (aa*4), length ff, 255*aa, crc aa*4, 55
    unsigned n = 0, run = 0;
    frame[n++] = 0xaa; frame[n++] = 0xaa; frame[n++] = 0xaa; frame[n++] = 0x94;
    for(unsigned i = 0; i < 4 + 1 + 255 + 4; i++){
        uint8_t byte = (i == 4) ? 0xff : 0xaa;
        frame[n++] = byte;
        run = (byte == 0xaa) ? run + 1 : 0;
        if(run == 2){ frame[n++] = 0x55; run = 0; }
    }
    frame[n++] = 0x55;
    CHECK(n <= MIN_FORWARD_BUFFER_SIZE);
    setup();
    feed(frame, n);
    CHECK_EQ(rxCount, 1);
    CHECK_EQ(rx[0].length, n);
    CHECK_MEM(rx[0].data, frame, n);
}

TEST(forward_without_memory_recovers){
    setup();
    heap_failAfter(0);
    feed(TRANSPORT, sizeof(TRANSPORT));         //forwarded, but no new buffer
    CHECK_EQ(rxCount, 1);
    feed(TRANSPORT, sizeof(TRANSPORT));         //dropped
    feed(HELLO, sizeof(HELLO));                 //dropped as well
    CHECK_EQ(rxCount, 1);
    heap_failAfter(-1);
    feed(TRANSPORT, sizeof(TRANSPORT));
    CHECK_EQ(rxCount, 2);
}
