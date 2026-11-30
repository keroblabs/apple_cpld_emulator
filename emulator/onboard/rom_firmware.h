#ifndef rom_firmware_h
#define rom_firmware_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Assemble and publish the firmware sources assigned to their runtime slots.
// Call before memory_controller_init() and before CPU execution or ROM export.
bool_t rom_firmware_init(void);

#ifdef __cplusplus
}
#endif

#endif /* rom_firmware_h */
