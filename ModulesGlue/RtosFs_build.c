/*
 * Builds Modules/RtosFs/ff.c.
 *
 * RtosFs' f_open returns the file pointer, and on an error the FRESULT code cast to a pointer (1 to 19) instead of
 * NULL. Fibernet's code and parts of TTerm (TTerm_cwd.c: "if(!out)") test the result for NULL and would use such
 * a value as a file. So the library's f_open is built under another name here, and the f_open everyone calls
 * turns its error codes into NULL. The error code itself is lost, which is what Fibernet's own FatFs copy did.
 */
#define f_open RTOSFS_f_open
#include "../Modules/RtosFs/ff.c"
#undef f_open

//anything below this cannot be a pointer to a file object, it is an FRESULT (the largest is FR_INVALID_PARAMETER, 19)
#define RTOSFS_FOPEN_ERROR_LIMIT 0xff

FIL * f_open(const TCHAR * path, BYTE mode){
    FIL * fp = RTOSFS_f_open(path, mode);
    if((uintptr_t) fp < RTOSFS_FOPEN_ERROR_LIMIT) return NULL;
    return fp;
}
