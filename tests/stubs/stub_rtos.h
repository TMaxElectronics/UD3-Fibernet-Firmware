/*
 * FreeRTOS for the host tests: a checked heap, a clock that only moves when the firmware waits, and tasks that are
 * recorded instead of started.
 */
#ifndef STUB_RTOS_H
#define STUB_RTOS_H

#include "FreeRTOS.h"
#include "task.h"
#include "stream_buffer.h"
#include "semphr.h"

//---- heap: freed blocks are never reused, so AddressSanitizer reports any later access; double frees fail the test
unsigned heap_blocks(void);                     //number of blocks currently allocated
size_t heap_bytes(void);
int heap_isAllocated(const void * ptr);         //ptr is the start of a block that isn't freed
TickType_t heap_freedAt(const void * ptr);       //rtos_ticks when the block was freed
void heap_failAfter(int allocations);           //the allocations after this many return NULL (-1: never)
extern uint8_t heap_fill;                       //content of new blocks: garbage as in a used heap, set to 0 for the heap after a reset
void heap_setFree(size_t bytes);                //what xPortGetFreeHeapSize() returns, 0: calculated

//---- time
extern TickType_t rtos_ticks;
extern void (*rtos_onDelay)(TickType_t ticks);  //called in every vTaskDelay()

//---- tasks: xTaskCreate() only records them, task_run() calls the task function until it ends
unsigned task_exists(const char * name);
void * task_parameter(const char * name);
void task_run(const char * name);
void task_call(void (*function)(void *), void * parameter);
void task_stop(void) __attribute__((noreturn)); //leaves the running task: vTaskDelete(NULL), or nothing left to wait for
extern int task_createResult;                   //what xTaskCreate() returns

//---- mutexes: taking one twice fails the test
extern BaseType_t rtos_schedulerState;
extern unsigned rtos_mutexesHeld;
extern unsigned rtos_mutexTakes;

#endif
