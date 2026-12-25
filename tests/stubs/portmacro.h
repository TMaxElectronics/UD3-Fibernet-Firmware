/*
 * FreeRTOS port for the host tests: only the types and macros the headers need. No scheduler runs, see stub_rtos.c.
 * The types have the PIC32's sizes (long is 64 bit on the host).
 */
#ifndef PORTMACRO_H
#define PORTMACRO_H

#include <stdint.h>
#include <stddef.h>
#include <xc.h>

#define portCHAR        char
#define portLONG        int32_t
#define portSHORT       short
#define portSTACK_TYPE  uint32_t
#define portBASE_TYPE   int32_t

typedef uint32_t StackType_t;
typedef int32_t BaseType_t;
typedef uint32_t UBaseType_t;
typedef uint32_t TickType_t;

#define portMAX_DELAY           ((TickType_t) 0xffffffffUL)
#define portTICK_TYPE_IS_ATOMIC 1
#define portBYTE_ALIGNMENT      8
#define portSTACK_GROWTH        (-1)
#define portTICK_PERIOD_MS      ((TickType_t) 1000 / configTICK_RATE_HZ)

#define portDISABLE_INTERRUPTS()
#define portENABLE_INTERRUPTS()
#define portENTER_CRITICAL()
#define portEXIT_CRITICAL()
#define portYIELD()
#define portSET_INTERRUPT_MASK_FROM_ISR() 0
#define portCLEAR_INTERRUPT_MASK_FROM_ISR(X) (void) (X)
#define portEND_SWITCHING_ISR(X) (void) (X)
#define portASSERT_IF_IN_ISR()
#define portNOP()
#define portTASK_FUNCTION_PROTO(F, P) void F(void * P)
#define portTASK_FUNCTION(F, P) void F(void * P)

#endif
