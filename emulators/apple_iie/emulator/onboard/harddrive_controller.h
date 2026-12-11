#ifndef harddrive_controller_h
#define harddrive_controller_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Registers the static STATUS, READ_BLOCK and WRITE_BLOCK handlers.
bool_t harddrive_controller_init(void);

#ifdef __cplusplus
}
#endif

#endif /* harddrive_controller_h */
