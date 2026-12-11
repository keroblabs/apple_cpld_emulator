/*
 * Private contract between the portable runtime and a board port.
 * A build supplies exactly one implementation of the board operations.
 */
#ifndef TIMA_FIBER_BOARD_PORT_H
#define TIMA_FIBER_BOARD_PORT_H

#include <stddef.h>
#include <stdint.h>

#include "fiber_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Notify the scheduler of a 1 ms tick. */
typedef void (*tick_isr_t)(void);

/* With scheduling masked, select the next context after saving cur_sp. */
typedef void * (*sched_swap_t)(void * cur_sp);

/* Query the outgoing fiber before switching, with scheduling masked. */
typedef bool_t (*current_is_terminating_t)(void);

/* Entry point for a newly-created context. It does not return. */
typedef void (*trampoline_t)(void);

typedef struct fiber_cb_t_
{
    tick_isr_t tick_isr;
    sched_swap_t sched_swap;
    current_is_terminating_t current_is_terminating;
    trampoline_t trampoline;
} fiber_cb_t;

typedef struct stack_data_t_
{
    void * stack_base;
    void * allocation;
    size_t stack_size;
} stack_data_t;

typedef enum
{
    FIBER_STACK_INIT = 0,
    FIBER_STACK_ALLOCATE,
    FIBER_STACK_FREE,
} stack_op_t;

/* The callback table is required and remains valid for the runtime's lifetime.
 * The port must not modify it. */
void fiber_port_init(uint32_t period_ms, fiber_cb_t * cb);

/* ALLOCATE reads stack_size and fills allocation and an aligned stack_base.
 * The descriptor must not already own a stack.
 * INIT prepares a context on the supplied stack, leaving the low word for the
 * canary. It replaces stack_base with the saved context; pass a descriptor copy.
 * FREE releases the original allocation and clears the descriptor on success.
 * Call INIT and FREE with scheduling masked. Failure leaves the descriptor
 * unchanged. */
bool_t fiber_port_stack(stack_op_t operation, stack_data_t * stack_data);

/* Request a switch, deferring it while the port's IRQ mask is held. */
void     fiber_port_request_switch(void);

/* Save/mask and restore the previous state. These must work before
 * fiber_port_init() and nest via the returned token. Restoring an enabled
 * state may dispatch a pending switch synchronously on a cooperative port. */
uint32_t fiber_port_irq_lock(void);
void     fiber_port_irq_unlock(uint32_t prev);

/* Non-returning fault handling, including with scheduling masked. */
#ifdef __cplusplus
[[noreturn]]
#else
_Noreturn
#endif
void     fiber_port_fatal(uint32_t code);

#ifdef __cplusplus
}
#endif

#endif /* TIMA_FIBER_BOARD_PORT_H */
