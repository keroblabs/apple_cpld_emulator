#ifndef boot_stage1_controller_h
#define boot_stage1_controller_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Register BOOT_STAGE1 ($11) after iomem_controller_init().
bool_t boot_stage1_controller_init(void);

#ifdef IOMEM_CONTROLLER_TEST
typedef enum boot_stage1_test_fault_t_
{
    BOOT_STAGE1_TEST_FAULT_NONE = 0,
    BOOT_STAGE1_TEST_FAULT_NO_RESPONSE,
    BOOT_STAGE1_TEST_FAULT_STATUS,
    BOOT_STAGE1_TEST_FAULT_LENGTH_HIGH,
    BOOT_STAGE1_TEST_FAULT_LENGTH_LOW,
    BOOT_STAGE1_TEST_FAULT_TRUNCATE
} boot_stage1_test_fault_t;

// Verification-only image selection for error-envelope tests. Production
// startup always uses the generated XA image linked into the executable.
void boot_stage1_controller_test_set_image(const uint8_t *image,
                                           uint16_t image_size);
// Mutate the registered service response while retaining the production CPU,
// IOMEM dispatcher, SPI master, mailbox RTL and physical SRAM path.
void boot_stage1_controller_test_set_fault(boot_stage1_test_fault_t fault,
                                           uint16_t payload_offset);
#endif

#ifdef __cplusplus
}
#endif

#endif /* boot_stage1_controller_h */
