#ifndef boot_stage1_stream_h
#define boot_stage1_stream_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"

#define BOOT_STAGE1_OPCODE          0x11u
#define BOOT_STAGE1_IMAGE_SIZE      256u
#define BOOT_STAGE1_RESPONSE_LENGTH  0x0100u

typedef struct boot_stage1_stream_t_
{
    const uint8_t *image;
    uint16_t image_size;
    uint16_t offset;
    bool_t initialized;
} boot_stage1_stream_t;

// Bind a transfer to an assembled Stage 1 artifact. Invalid or absent images
// fail closed and cannot produce a partial success response.
bool_t boot_stage1_stream_init(boot_stage1_stream_t *stream,
                               const uint8_t *image, uint16_t image_size);
bool_t boot_stage1_stream_next(boot_stage1_stream_t *stream,
                               uint8_t *next_byte);

#ifdef __cplusplus
}
#endif

#endif /* boot_stage1_stream_h */
