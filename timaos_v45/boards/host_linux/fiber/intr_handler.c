#include "intr_handler.h"
#include "fiber.h"
#include "fiber_board_port.h"

#include <inttypes.h>

static bool_t irq_enabled = TRUE;

// The mask models scheduler exclusion on one OS thread, not POSIX signals.
void intr_global_set_enabled(bool_t enabled)
{
    irq_enabled = enabled;
    if (enabled) hosted_fiber_dispatch_pending();
}

bool_t intr_global_is_enabled(void)
{
    return irq_enabled;
}

void intr_handler_call_crash(uint32_t cause)
{
    fprintf(stderr, "fiber runtime crash (0x%08" PRIx32 ")\n", cause);
    abort();
}

_Noreturn void fiber_port_fatal(uint32_t code)
{
    intr_handler_call_crash(code);
}

void _cpu_disable_irq(void)
{
    fiber_critical_enter();
}

void _cpu_enable_irq(void)
{
    fiber_critical_exit();
}
