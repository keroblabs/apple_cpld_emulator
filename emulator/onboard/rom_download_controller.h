#ifndef rom_download_controller_h
#define rom_download_controller_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Register BOOT_DOWNLOAD ($10) after iomem_controller_init().
bool_t rom_download_controller_init(void);

#ifdef IOMEM_CONTROLLER_TEST
typedef enum rom_download_test_fault_t_
{
    ROM_DOWNLOAD_TEST_FAULT_NONE = 0,
    ROM_DOWNLOAD_TEST_FAULT_NO_RESPONSE,
    ROM_DOWNLOAD_TEST_FAULT_STATUS,
    ROM_DOWNLOAD_TEST_FAULT_LENGTH,
    ROM_DOWNLOAD_TEST_FAULT_RECORD,
    ROM_DOWNLOAD_TEST_FAULT_PAGE_COUNT,
    ROM_DOWNLOAD_TEST_FAULT_EARLY_END,
    ROM_DOWNLOAD_TEST_FAULT_TRUNCATE
} rom_download_test_fault_t;

// Verification-only mutation of bytes emitted by the normal registered ROM
// service. The CPU and every SPI/IOMEM/MMU/SRAM transfer remain real RTL.
void rom_download_controller_test_set_fault(rom_download_test_fault_t fault,
                                            uint16_t payload_offset);
#endif

#ifdef __cplusplus
}
#endif

#endif /* rom_download_controller_h */
