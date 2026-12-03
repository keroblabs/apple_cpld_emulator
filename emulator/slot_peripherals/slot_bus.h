#ifndef slot_bus_h
#define slot_bus_h

#include "types.h"

typedef struct {
    uint16_t address;
    uint8_t data;
    bool_t is_read;
    bool_t reset_n;
    bool_t valid;
    bool_t devsel_n;
    bool_t iosel_n;
    bool_t iostb_n;
    bool_t c0bx_n;
} slot_bus_cycle_t;

typedef struct {
    void *context;
    // Return TRUE only when the card drives a byte on a qualified read.
    bool_t (*access)(void *context, const slot_bus_cycle_t *cycle, uint8_t *data_out);
    void (*tick)(uint64_t cycles);
    // Optional physical responder identity for collision diagnostics.
    unsigned (*driver_id)(void *context);
} slot_bus_device_t;

#endif
