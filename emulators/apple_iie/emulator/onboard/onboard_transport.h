#ifndef onboard_transport_h
#define onboard_transport_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"
#include "rtl_model.h"

// Called after the production startup path resets the Verilated model and its
// software state. A full emulator restart is the supported recovery from an
// IOMEM timeout fault; do not retry a desynchronized command in the same run.
bool_t onboard_transport_startup(cpld_data_t *cpld);

#ifdef __cplusplus
}
#endif

#endif /* onboard_transport_h */
