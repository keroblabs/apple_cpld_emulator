#ifndef TIMA_HEAP_H
#define TIMA_HEAP_H

#include "types.h"

typedef void (*heap_handler_t)(uint8_t cause);

typedef struct _heap_t
{
    uint8_t * memory;
    uint32_t size;
    uint32_t used;
    heap_handler_t error_hdl;
} heap_t;

enum
{
    HEAP_ERROR_NO_MEMORY,
    HEAP_ERROR_CORRUPTED,
    HEAP_ERROR_INVALID
};

// Initialize before sharing the heap. Storage is trimmed to provide fundamental alignment.
// An unusable buffer leaves a disabled heap with heap_size() == 0.
void heap_init(heap_t * heap, uint8_t * buffer, uint32_t size);

// Error and debug callbacks run under the heap guard. Do not block, yield or use this heap.
void heap_set_error_handler(heap_t * heap, heap_handler_t handler);
bool_t heap_list_debug(ptr_print_t print, heap_t * heap);
bool_t heap_check(heap_t * heap);

uint32_t heap_in_use(heap_t * heap);
uint32_t heap_size(heap_t * heap);

// With USE_FIBER, heap metadata is protected by the fiber critical section.
void * heap_malloc(heap_t * heap, uint32_t size);
void heap_free(heap_t * heap, void * memory);

#endif // TIMA_HEAP_H
