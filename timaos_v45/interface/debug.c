#include "debug.h"
#include "system.h"

#include <stdatomic.h>

#define DEBUG_BUFFER_SIZE 2048u
#define DEBUG_BAUD_RATE 115200u

static device_t debug_device;
static char debug_buffer[DEBUG_BUFFER_SIZE];
static atomic_flag debug_busy = ATOMIC_FLAG_INIT;

static bool_t debug_try_acquire(void)
{
    return !atomic_flag_test_and_set_explicit(&debug_busy, memory_order_acquire);
}

static void debug_release(void)
{
    atomic_flag_clear_explicit(&debug_busy, memory_order_release);
}

void debug_init(void)
{
#ifdef DEV_PRINTK
    if (!debug_try_acquire()) return;

    if (debug_device.device_ptr == NULL && device_open_ex(DEV_PRINTK, &debug_device))
    {
        uint32_t baud = DEBUG_BAUD_RATE;
        device_ioctrl(&debug_device, DEVICE_SET_CONFIG_DATA, &baud);
    }

    debug_release();
#endif
}

int debug_printk(const char * fmt, ...)
{
    if (fmt == NULL || !debug_try_acquire()) return -1;
    if (debug_device.device_ptr == NULL)
    {
        debug_release();
        return 0;
    }

    va_list args;
    va_start(args, fmt);
    int result = vsnprintf(debug_buffer, sizeof(debug_buffer), fmt, args);
    va_end(args);

    if (result > 0)
    {
        uint32_t size = (uint32_t)MIN((size_t)result, sizeof(debug_buffer) - 1u);
        uint32_t written = device_write_buffer(&debug_device, (uint8_t *)debug_buffer, size);
        result = written <= size ? (int)written : -1;
    }

    debug_release();
    return result;
}

bool_t debug_read_input(char * out)
{
    if (out == NULL || !debug_try_acquire()) return FALSE;

    char byte = '\0';
    bool_t read = device_is_rx_pending(&debug_device) != 0 &&
                  device_read_buffer(&debug_device, (uint8_t *)&byte, sizeof(byte)) != 0;
    debug_release();
    if (read) *out = byte;
    return read;
}

DECLARE_INIT_DEBUG_SECTION(debug_init);
