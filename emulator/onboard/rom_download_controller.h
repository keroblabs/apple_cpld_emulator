#ifndef rom_download_controller_h
#define rom_download_controller_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Register BOOT_DOWNLOAD ($10) after iomem_controller_init().
bool_t rom_download_controller_init(void);

#ifdef __cplusplus
}
#endif

#endif /* rom_download_controller_h */
