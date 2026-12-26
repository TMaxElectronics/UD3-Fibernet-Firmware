#include <string.h>
#include <setjmp.h>
#include <sanitizer/asan_interface.h>
#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include "stub_rtos.h"

//---------------------------------------------------------------------------------------------------------------- heap
#define ARENA_SIZE  (16u * 1024u * 1024u)
#define REDZONE     32u
#define MAX_BLOCKS  65536u

static uint8_t arena[ARENA_SIZE] __attribute__((aligned(16)));
static size_t arenaUsed = 0;
static struct{ uint8_t * ptr; size_t size; int freed; TickType_t freedAt; } blocks[MAX_BLOCKS];
static unsigned blockCount = 0;
static int allocationsLeft = -1;
static size_t reportedFree = 0;
uint8_t heap_fill = 0xa5;

void * pvPortMalloc(size_t size){
    if(allocationsLeft == 0) return NULL;
    if(allocationsLeft > 0) allocationsLeft--;
    if(arenaUsed == 0) ASAN_POISON_MEMORY_REGION(arena, ARENA_SIZE);
    //more than the real heap has
    if(size > configTOTAL_HEAP_SIZE) return NULL;

    arenaUsed += REDZONE;
    if(arenaUsed + size + 16 > ARENA_SIZE || blockCount == MAX_BLOCKS) FAIL("the test heap is full");
    uint8_t * ptr = &arena[arenaUsed];
    arenaUsed += (size + 15) & ~(size_t) 15;
    ASAN_UNPOISON_MEMORY_REGION(ptr, size);
    memset(ptr, heap_fill, size);
    blocks[blockCount].ptr = ptr;
    blocks[blockCount++].size = size;
    return ptr;
}

void vPortFree(void * ptr){
    if(ptr == NULL) return;
    for(unsigned i = 0; i < blockCount; i++){
        if(blocks[i].ptr != ptr) continue;
        if(blocks[i].freed) FAIL("block of %zu bytes freed twice", blocks[i].size);
        blocks[i].freed = 1;
        blocks[i].freedAt = rtos_ticks;
        ASAN_POISON_MEMORY_REGION(ptr, blocks[i].size);
        return;
    }
    FAIL("vPortFree() of something that isn't a heap block");
}

unsigned heap_blocks(void){
    unsigned count = 0;
    for(unsigned i = 0; i < blockCount; i++) count += !blocks[i].freed;
    return count;
}

size_t heap_bytes(void){
    size_t bytes = 0;
    for(unsigned i = 0; i < blockCount; i++) if(!blocks[i].freed) bytes += blocks[i].size;
    return bytes;
}

int heap_isAllocated(const void * ptr){
    for(unsigned i = 0; i < blockCount; i++) if(blocks[i].ptr == ptr) return !blocks[i].freed;
    return 0;
}

TickType_t heap_freedAt(const void * ptr){
    for(unsigned i = 0; i < blockCount; i++) if(blocks[i].ptr == ptr && blocks[i].freed) return blocks[i].freedAt;
    FAIL("the block wasn't freed");
}

void heap_failAfter(int allocations){ allocationsLeft = allocations; }
void heap_setFree(size_t bytes){ reportedFree = bytes; }

size_t xPortGetFreeHeapSize(void){
    if(reportedFree != 0) return reportedFree;
    size_t used = heap_bytes();
    return used > configTOTAL_HEAP_SIZE ? 0 : configTOTAL_HEAP_SIZE - used;
}

size_t xPortGetMinimumEverFreeHeapSize(void){ return xPortGetFreeHeapSize(); }

//---------------------------------------------------------------------------------------------------------------- time
TickType_t rtos_ticks = 1000;
void (*rtos_onDelay)(TickType_t ticks) = NULL;

TickType_t xTaskGetTickCount(void){ return rtos_ticks; }

void vTaskDelay(const TickType_t ticks){
    rtos_ticks += ticks;
    if(rtos_onDelay != NULL) rtos_onDelay(ticks);
}

//--------------------------------------------------------------------------------------------------------------- tasks
static struct{ const char * name; TaskFunction_t function; void * parameter; } tasks[32];
static unsigned taskCount = 0;
static jmp_buf * runningTask = NULL;
int task_createResult = pdPASS;

BaseType_t xTaskCreate(TaskFunction_t function, const char * const name, const configSTACK_DEPTH_TYPE stackDepth,
                       void * const parameter, UBaseType_t priority, TaskHandle_t * const handle){
    if(task_createResult != pdPASS) return task_createResult;
    if(taskCount == 32) FAIL("too many tasks");
    tasks[taskCount].name = name;
    tasks[taskCount].function = function;
    tasks[taskCount++].parameter = parameter;
    if(handle != NULL) *handle = NULL;
    return pdPASS;
}

//the newest task with that name
static int findTask(const char * name){
    for(int i = (int) taskCount - 1; i >= 0; i--) if(strcmp(tasks[i].name, name) == 0) return i;
    return -1;
}

unsigned task_exists(const char * name){ return findTask(name) >= 0; }

void * task_parameter(const char * name){
    int task = findTask(name);
    if(task < 0) FAIL("task \"%s\" was not created", name);
    return tasks[task].parameter;
}

void task_call(void (*function)(void *), void * parameter){
    jmp_buf here;
    jmp_buf * outer = runningTask;
    if(setjmp(here) == 0){
        runningTask = &here;
        function(parameter);
    }
    runningTask = outer;
}

void task_run(const char * name){
    int task = findTask(name);
    if(task < 0) FAIL("task \"%s\" was not created", name);
    task_call(tasks[task].function, tasks[task].parameter);
}

void task_stop(void){
    if(runningTask == NULL) FAIL("the firmware waits forever or deletes its task outside of a task");
    longjmp(*runningTask, 1);
}

void vTaskDelete(TaskHandle_t task){
    if(task != NULL) FAIL("vTaskDelete() of another task");
    task_stop();
}

//------------------------------------------------------------------------------------------------ semaphores and mutexes
BaseType_t rtos_schedulerState = taskSCHEDULER_RUNNING;
unsigned rtos_mutexesHeld = 0;
unsigned rtos_mutexTakes = 0;

typedef struct{ int taken; } FakeMutex;

BaseType_t xTaskGetSchedulerState(void){ return rtos_schedulerState; }

QueueHandle_t xQueueCreateMutex(const uint8_t type){
    static FakeMutex mutexes[8];
    static unsigned count = 0;
    if(count == 8) FAIL("too many mutexes");
    return (QueueHandle_t) &mutexes[count++];
}

BaseType_t xQueueSemaphoreTake(QueueHandle_t semaphore, TickType_t ticks){
    FakeMutex * mutex = (FakeMutex *) semaphore;
    if(mutex == NULL) FAIL("take of a mutex that doesn't exist");
    if(mutex->taken) FAIL("deadlock: mutex taken twice");
    mutex->taken = 1;
    rtos_mutexesHeld++;
    rtos_mutexTakes++;
    return pdTRUE;
}

//xSemaphoreGive() is this queue call without an item
BaseType_t xQueueGenericSend(QueueHandle_t queue, const void * const item, TickType_t ticks, const BaseType_t position){
    FakeMutex * mutex = (FakeMutex *) queue;
    if(item != NULL) FAIL("queues are not part of the stubs");
    if(mutex == NULL || !mutex->taken) FAIL("give of a mutex that wasn't taken");
    mutex->taken = 0;
    rtos_mutexesHeld--;
    return pdTRUE;
}

//------------------------------------------------------------------------------------------------------ stream buffers
typedef struct{ size_t size; size_t length; uint8_t data[]; } FakeStream;

StreamBufferHandle_t xStreamBufferGenericCreate(size_t size, size_t trigger, BaseType_t isMessageBuffer){
    FakeStream * stream = pvPortMalloc(sizeof(FakeStream) + size);
    stream->size = size;
    stream->length = 0;
    return (StreamBufferHandle_t) stream;
}

size_t xStreamBufferSend(StreamBufferHandle_t handle, const void * data, size_t length, TickType_t ticks){
    FakeStream * stream = (FakeStream *) handle;
    //as FreeRTOS: configASSERT(pvTxData), and configASSERT(xCount > 0) in prvWriteBytesToBuffer
    if(data == NULL || length == 0){ fprintf(stderr, "xStreamBufferSend: assert (no data)\n"); abort(); }
    if(length > stream->size - stream->length){
        length = stream->size - stream->length;
        rtos_ticks += ticks;
    }
    memcpy(&stream->data[stream->length], data, length);
    stream->length += length;
    return length;
}

size_t xStreamBufferReceive(StreamBufferHandle_t handle, void * data, size_t length, TickType_t ticks){
    FakeStream * stream = (FakeStream *) handle;
    if(stream->length == 0){
        if(ticks == portMAX_DELAY) task_stop();
        rtos_ticks += ticks;
        return 0;
    }
    if(length > stream->length) length = stream->length;
    memcpy(data, stream->data, length);
    memmove(stream->data, &stream->data[length], stream->length - length);
    stream->length -= length;
    return length;
}
