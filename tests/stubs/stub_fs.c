#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include "test.h"
#include "stub_fs.h"

typedef struct{ int used; char path[300]; BYTE attributes; char * data; size_t length; } Node;
static Node nodes[128];
typedef struct{ FIL * fil; Node * node; size_t position; BYTE mode; } OpenFile;
static OpenFile files[16];
static unsigned openDirs = 0;

size_t fs_freeSpace = 1u << 30;
FRESULT fs_readResult = FR_OK, fs_writeResult = FR_OK, fs_openResult = FR_OK;

//"/a/b" without a trailing slash, "/" is ""
static void normalise(char * dst, const char * path){
    if(path == NULL) FAIL("file system call with a NULL path");
    size_t length = 0;
    dst[0] = 0;
    while(*path){
        while(*path == '/') path++;
        size_t part = strcspn(path, "/");
        if(part == 0) break;
        if(length + part + 2 > 299) FAIL("path too long for the test file system");
        dst[length++] = '/';
        memcpy(&dst[length], path, part);
        length += part;
        dst[length] = 0;
        path += part;
    }
}

static Node * find(const char * path){
    char name[300];
    normalise(name, path);
    for(int i = 0; i < 128; i++) if(nodes[i].used && strcasecmp(nodes[i].path, name) == 0) return &nodes[i];
    return NULL;
}

static unsigned parentExists(const char * path){
    char name[300];
    normalise(name, path);
    char * slash = strrchr(name, '/');
    if(slash == NULL || slash == name) return 1;
    *slash = 0;
    Node * parent = find(name);
    return parent != NULL && (parent->attributes & AM_DIR);
}

static unsigned isRoot(const char * path){ char name[300]; normalise(name, path); return name[0] == 0; }

//is the node directly inside the directory?
static unsigned isChild(const Node * node, const char * directory){
    size_t length = strlen(directory);
    return node->used && strncasecmp(node->path, directory, length) == 0 && node->path[length] == '/' && strchr(&node->path[length + 1], '/') == NULL;
}

static Node * add(const char * path, BYTE attributes){
    for(int i = 0; i < 128; i++){
        if(nodes[i].used) continue;
        memset(&nodes[i], 0, sizeof(Node));
        nodes[i].used = 1;
        nodes[i].attributes = attributes;
        nodes[i].data = calloc(1, 1);
        normalise(nodes[i].path, path);
        return &nodes[i];
    }
    FAIL("too many files");
}

static void append(Node * node, size_t position, const void * data, size_t length){
    if(position + length > node->length){
        node->data = realloc(node->data, position + length + 1);
        node->length = position + length;
        node->data[node->length] = 0;
    }
    memcpy(&node->data[position], data, length);
}

void fs_addFile(const char * path, const void * data, size_t length){
    if(!parentExists(path)) FAIL("no directory for %s", path);
    append(add(path, AM_ARC), 0, data, length);
}
void fs_addText(const char * path, const char * text){ fs_addFile(path, text, strlen(text)); }
void fs_addDir(const char * path){ add(path, AM_DIR); }
void fs_setAttributes(const char * path, BYTE attributes){ find(path)->attributes = attributes; }
unsigned fs_exists(const char * path){ return find(path) != NULL; }
const char * fs_content(const char * path){
    Node * node = find(path);
    if(node == NULL) FAIL("%s doesn't exist", path);
    return node->data;
}
size_t fs_size(const char * path){ fs_content(path); return find(path)->length; }
unsigned fs_openFiles(void){
    unsigned count = openDirs;
    for(int i = 0; i < 16; i++) count += files[i].fil != NULL;
    return count;
}

//-------------------------------------------------------------------------------------------------------------- ff.h API
static OpenFile * fileOf(FIL * fil){
    for(int i = 0; i < 16; i++) if(fil != NULL && files[i].fil == fil) return &files[i];
    FAIL("use of a file that isn't open");
}

//as RtosFs with its fixes: NULL and the reason
#define OPEN_FAILS(RESULT) do{ if(result != NULL) *result = (RESULT); return NULL; }while(0)
FIL * f_openEx(const TCHAR * path, BYTE mode, FRESULT * result){
    if(result != NULL) *result = FR_OK;
    if(fs_openResult != FR_OK) OPEN_FAILS(fs_openResult);
    Node * node = find(path);
    if(isRoot(path)) OPEN_FAILS(FR_INVALID_NAME);
    if(!parentExists(path)) OPEN_FAILS(FR_NO_PATH);
    if(node != NULL && (node->attributes & AM_DIR)) OPEN_FAILS(FR_NO_FILE);
    if(node == NULL){
        if(!(mode & (FA_CREATE_ALWAYS | FA_CREATE_NEW | FA_OPEN_ALWAYS))) OPEN_FAILS(FR_NO_FILE);
        node = add(path, AM_ARC);
    }else if(mode & FA_CREATE_NEW) OPEN_FAILS(FR_EXIST);
    else if((mode & FA_WRITE) && (node->attributes & AM_RDO)) OPEN_FAILS(FR_DENIED);
    if(mode & FA_CREATE_ALWAYS){ node->length = 0; node->data[0] = 0; }

    FIL * fil = pvPortMalloc(sizeof(FIL));
    if(fil == NULL) OPEN_FAILS(FR_NOT_ENOUGH_CORE);
    memset(fil, 0, sizeof(FIL));
    fil->obj.objsize = node->length;
    for(int i = 0; i < 16; i++){
        if(files[i].fil != NULL) continue;
        files[i] = (OpenFile){fil, node, (mode & FA_OPEN_APPEND) == FA_OPEN_APPEND ? node->length : 0, mode};
        return fil;
    }
    FAIL("too many open files");
}

FIL * f_open(const TCHAR * path, BYTE mode){ return f_openEx(path, mode, NULL); }

FRESULT f_close(FIL * fil){ fileOf(fil)->fil = NULL; vPortFree(fil); return FR_OK; }

FRESULT f_read(FIL * fil, void * buffer, UINT length, UINT * read){
    OpenFile * file = fileOf(fil);
    *read = 0;
    if(fs_readResult != FR_OK) return fs_readResult;
    if(!(file->mode & FA_READ)) return FR_DENIED;
    size_t left = file->position < file->node->length ? file->node->length - file->position : 0;
    if(length > left) length = left;
    memcpy(buffer, &file->node->data[file->position], length);
    file->position += length;
    fil->fptr = file->position;
    *read = length;
    return FR_OK;
}

//a full card is no error for FatFs: fewer bytes are written
FRESULT f_write(FIL * fil, const void * data, UINT length, UINT * written){
    OpenFile * file = fileOf(fil);
    *written = 0;
    if(fs_writeResult != FR_OK) return fs_writeResult;
    if(!(file->mode & FA_WRITE)) return FR_DENIED;
    if(length > fs_freeSpace) length = fs_freeSpace;
    fs_freeSpace -= length;
    append(file->node, file->position, data, length);
    file->position += length;
    fil->fptr = file->position;
    fil->obj.objsize = file->node->length;
    *written = length;
    return FR_OK;
}

FRESULT f_lseek(FIL * fil, FSIZE_t position){ fileOf(fil)->position = position; fil->fptr = position; return FR_OK; }

//FF_USE_STRFUNC 1 (CR is kept), FF_LFN_UNICODE 2 and FF_STRF_ENCODE 3: at most len - 4 characters are returned
TCHAR * f_gets(TCHAR * buffer, int length, FIL * fil){
    int count = 0;
    UINT read;
    while(count < length - 4){
        if(f_read(fil, &buffer[count], 1, &read) != FR_OK || read != 1) break;
        if(buffer[count++] == '\n') break;
    }
    buffer[count] = 0;
    return count ? buffer : NULL;
}

int f_puts(const TCHAR * text, FIL * fil){ UINT written; f_write(fil, text, strlen(text), &written); return written; }

int f_printf(FIL * fil, const TCHAR * format, ...){
    char text[512];
    va_list arg;
    va_start(arg, format);
    vsnprintf(text, sizeof(text), format, arg);
    va_end(arg);
    return f_puts(text, fil);
}

FRESULT f_opendir(DIR * dir, const TCHAR * path){
    Node * node = find(path);
    if(!isRoot(path) && (node == NULL || !(node->attributes & AM_DIR))) return FR_NO_PATH;
    memset(dir, 0, sizeof(DIR));
    dir->obj.sclust = node ? node - nodes + 1 : 0;
    dir->obj.id = 0x4711;
    openDirs++;
    return FR_OK;
}

FRESULT f_closedir(DIR * dir){
    if(dir->obj.id != 0x4711) FAIL("f_closedir() of a directory that isn't open");
    dir->obj.id = 0;
    openDirs--;
    return FR_OK;
}

FRESULT f_readdir(DIR * dir, FILINFO * info){
    if(dir->obj.id != 0x4711) FAIL("f_readdir() of a directory that isn't open");
    const char * path = dir->obj.sclust ? nodes[dir->obj.sclust - 1].path : "";
    memset(info, 0, sizeof(FILINFO));
    while(dir->dptr < 128){
        Node * node = &nodes[dir->dptr++];
        if(!isChild(node, path)) continue;
        info->fsize = node->length;
        info->fattrib = node->attributes;
        strncpy(info->fname, strrchr(node->path, '/') + 1, sizeof(info->fname) - 1);
        break;
    }
    return FR_OK;
}

FRESULT f_mkdir(const TCHAR * path){
    if(find(path) != NULL) return FR_EXIST;
    if(!parentExists(path)) return FR_NO_PATH;
    add(path, AM_DIR);
    return FR_OK;
}

FRESULT f_unlink(const TCHAR * path){
    Node * node = find(path);
    if(node == NULL) return FR_NO_FILE;
    if(node->attributes & AM_RDO) return FR_DENIED;
    for(int i = 0; i < 128; i++) if(isChild(&nodes[i], node->path)) return FR_DENIED;
    node->used = 0;
    return FR_OK;
}
