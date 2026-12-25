#ifndef STUB_KMEM_H
#define STUB_KMEM_H
#include <stdint.h>
#define KVA_TO_PA(X) ((uint32_t) (X) & 0x1fffffffu)
#endif
