#include <xc.h>
#include <stdint.h>

//largest data record (in bytes) THEX_parseString() accepts: dataBuffer must hold this many bytes
#define THEX_MAX_DATA 64
//line buffer that holds the longest accepted record: ':', count, address, type, data, checksum, CRLF and NUL
#define THEX_LINE_BUFFER_SIZE (11 + 2 * THEX_MAX_DATA + 3)

typedef enum{
    THEX_OK,
    THEX_EOF,
    THEX_CHKSM_ERROR,
    THEX_INCOMPATIBLE_STRING,     
    THEX_INVALID_ADDRESS,
} THexResult_t;

typedef struct{
    uint32_t addressOffset;
} THexFileInfo;


uint32_t THEX_parseString(THexFileInfo * currFile, char * string, uint32_t * chunkSize, uint8_t * dataBuffer);
uint16_t ahtous(char * data);
uint8_t ahtofc(char * data);
uint8_t ahtohc(char data);
unsigned THEX_verifyChecksum(char * string);
unsigned THEX_isAddressWritable(uint32_t addr);
unsigned THEX_isAddressValid(uint32_t addr);