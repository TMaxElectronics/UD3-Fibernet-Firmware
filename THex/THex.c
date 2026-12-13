/*
 * THex simple Intel HEX parser
 *
 * Copyright (c) 2020 Thorben Zethoff
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#include <xc.h>
#include <sys/kmem.h>

#include "include/THex.h"

//length of the record text, without the line ending
static uint32_t THEX_lineLength(const char * string){
    uint32_t len = 0;
    while(string[len] != 0 && string[len] != '\r' && string[len] != '\n') len++;
    return len;
}

static unsigned THEX_isHexDigit(char c){
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

/*
 * Parses one record (line) of an Intel HEX file. The line may end in CRLF, LF or nothing.
 * Returns the (physical) address of the data for a data record (dataBuffer then holds *chunkSize bytes), THEX_EOF for
 * the end record, THEX_OK for records without data, or an error code (THEX_CHKSM_ERROR, THEX_INCOMPATIBLE_STRING,
 * THEX_INVALID_ADDRESS).
 * dataBuffer must have room for THEX_MAX_DATA bytes: longer records are rejected.
 */
uint32_t THEX_parseString(THexFileInfo * currFile, char * string, uint32_t * chunkSize, uint8_t * dataBuffer){
    if(string[0] != ':') return THEX_INCOMPATIBLE_STRING;
    
    if(!THEX_verifyChecksum(string)) return THEX_CHKSM_ERROR;
    
    //the record must be exactly as long as its byte count says: ':' count(2) address(4) type(2) data checksum(2)
    uint8_t byteCount = ahtofc(&string[1]);
    if(THEX_lineLength(string) != 11U + 2U * byteCount) return THEX_INCOMPATIBLE_STRING;
    if(byteCount > THEX_MAX_DATA) return THEX_INCOMPATIBLE_STRING;
    
    //NULL file info means we just verify checksums
    if(currFile == 0) return THEX_OK;
    
    uint16_t address = ahtous(&string[3]);
    
    uint8_t currByte = 0;
    uint8_t type = ahtofc(&string[7]);
    
    switch(type){
        case 0:
            if(!THEX_isAddressValid(currFile->addressOffset | address)) return THEX_INVALID_ADDRESS;
            //NULL dataBuffer means we just check if the memory is inside the writable area of this chip
            if(dataBuffer == 0)  return THEX_OK;
            
            for(;currByte < byteCount; currByte++){
                dataBuffer[currByte] = ahtofc(&string[currByte*2+9]);
            }
            
            *chunkSize = byteCount;
            return currFile->addressOffset | address;
        case 1:
            return THEX_EOF;
        case 4:
            //extended linear address: the upper 16 bits of all following addresses
            if(byteCount != 2) return THEX_INCOMPATIBLE_STRING;
            currFile->addressOffset = (uint32_t) ahtous(&string[9]) << 16;
            break;
        default:
            return THEX_INCOMPATIBLE_STRING;
    }
    return THEX_OK;
}

uint16_t ahtous(char * data){
    return (ahtofc(&data[0]) << 8) | ahtofc(&data[2]);
}

uint8_t ahtofc(char * data){
    return (ahtohc(data[0]) << 4) | ahtohc(data[1]);
}

//converts one hex digit. Callers check the digits first (THEX_verifyChecksum), anything else gives 0
uint8_t ahtohc(char data){
    switch(data){
        case '0' ... '9':
            return data - '0';
        case 'A' ... 'F':
            return data - 'A' + 10;
        case 'a' ... 'f':
            return data - 'a' + 10;
        default:
            return 0;
    }
}

//checks that the record consists of whole hex bytes and that they add up to 0 (the last byte is the checksum)
unsigned THEX_verifyChecksum(char * string){
    uint32_t len = THEX_lineLength(string);
    
    //':' followed by at least count, address, type and checksum, and only whole bytes
    if(len < 11 || ((len - 1) % 2) != 0) return 0;
    
    uint32_t i;
    for(i = 1; i < len; i++){
        if(!THEX_isHexDigit(string[i])) return 0;
    }
    
    uint8_t sum = 0;
    for(i = 1; i < len; i += 2){
        sum += ahtofc(&string[i]);
    }
    return sum == 0;
}

unsigned THEX_isAddressValid(uint32_t addr){
    //is the address in PFM (program flash memory)?
    if(addr >= KVA_TO_PA(__KSEG0_PROGRAM_MEM_BASE)   &&  addr < KVA_TO_PA(__KSEG0_PROGRAM_MEM_BASE+__KSEG0_PROGRAM_MEM_LENGTH))   return 1;
    
    //is it part of the boot memory block                                                       the macro is WRONG :()
    if(addr >= KVA_TO_PA(__KSEG1_BOOT_MEM_BASE)      &&  addr < KVA_TO_PA(__KSEG1_BOOT_MEM_BASE+0xbef))         return 1;
    
    //is it pointing to configuration registers?
    if(addr >= KVA_TO_PA(__CONFIGSFRS_BASE)          &&  addr < KVA_TO_PA(__CONFIGSFRS_BASE+__CONFIGSFRS_LENGTH))                 return 1;
    
    //is it in the exception memory (will have debug things, vectors and stuff)?
    if(addr >= KVA_TO_PA(__EXCEPTION_MEM_BASE)       &&  addr < KVA_TO_PA(__EXCEPTION_MEM_BASE+__EXCEPTION_MEM_LENGTH))           return 1;
    
    return 0;
}

unsigned THEX_isAddressWritable(uint32_t addr){
    //is the address in PFM (program flash memory)?
    if(addr > KVA_TO_PA(__KSEG0_PROGRAM_MEM_BASE+__KSEG0_PROGRAM_MEM_LENGTH/2)   &&  addr < KVA_TO_PA(__KSEG0_PROGRAM_MEM_BASE+__KSEG0_PROGRAM_MEM_LENGTH))   return 1;
    
    //is it pointing to configuration registers?
    if(addr > KVA_TO_PA(__CONFIGSFRS_BASE)          &&  addr < KVA_TO_PA(__CONFIGSFRS_BASE+__CONFIGSFRS_LENGTH))                 return 1;
    return 0;
}