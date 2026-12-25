/*
 * Builds MIN frames for the tests, independently of min.c (whose own framing test_min.c checks against fixed bytes).
 */
#ifndef MIN_FRAME_H
#define MIN_FRAME_H

#include <stdint.h>
#include <string.h>

typedef struct{ uint8_t data[600]; unsigned length; } MinFrame;

static inline uint32_t minFrame_crc(const uint8_t * data, unsigned length){
    uint32_t crc = 0xffffffff;
    while(length--){
        crc ^= *data++;
        for(int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320 : crc >> 1;
    }
    return ~crc;
}

static inline MinFrame minFrame_wrap(const uint8_t * body, unsigned length){
    MinFrame frame = {{0xaa, 0xaa, 0xaa}, 3};
    uint32_t crc = minFrame_crc(body, length);
    unsigned run = 0;
    for(unsigned i = 0; i < length + 4; i++){
        uint8_t byte = i < length ? body[i] : crc >> (8 * (3 - (i - length)));
        frame.data[frame.length++] = byte;
        run = (byte == 0xaa) ? run + 1 : 0;
        if(run == 2){ frame.data[frame.length++] = 0x55; run = 0; }
    }
    frame.data[frame.length++] = 0x55;
    return frame;
}

static inline MinFrame minFrame_plain(uint8_t id, const void * payload, uint8_t length){
    uint8_t body[300] = {id, length};
    memcpy(&body[2], payload, length);
    return minFrame_wrap(body, 2 + length);
}

static inline MinFrame minFrame_transport(uint8_t id, uint32_t sequence, const void * payload, uint8_t length){
    uint8_t body[300] = {id | 0x80, sequence >> 24, sequence >> 16, sequence >> 8, sequence, length};
    memcpy(&body[6], payload, length);
    return minFrame_wrap(body, 6 + length);
}

#endif
