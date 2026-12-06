#ifndef boot_stage1_controller_h
#define boot_stage1_controller_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

// Register BOOT_STAGE1 ($11) after iomem_controller_init().
bool_t boot_stage1_controller_init(void);

#ifdef IOMEM_CONTROLLER_TEST
// Verification-only image selection for error-envelope tests. Production
// startup always uses the generated XA image linked into the executable.
void boot_stage1_controller_test_set_image(const uint8_t *image,
                                           uint16_t image_size);
#endif

#ifdef __cplusplus
}
#endif

#endif /* boot_stage1_controller_h */
