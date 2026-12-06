#include "boot_stage1_stream.h"

#include <string.h>

bool_t boot_stage1_stream_init(boot_stage1_stream_t *stream,
                               const uint8_t *image, uint16_t image_size)
{
    if (stream == NULL) return FALSE;
    memset(stream, 0, sizeof(*stream));
    if (image == NULL || image_size != BOOT_STAGE1_IMAGE_SIZE) return FALSE;

    stream->image = image;
    stream->image_size = image_size;
    stream->initialized = TRUE;
    return TRUE;
}

bool_t boot_stage1_stream_next(boot_stage1_stream_t *stream,
                               uint8_t *next_byte)
{
    if (stream == NULL || next_byte == NULL || !stream->initialized ||
        stream->offset >= stream->image_size) return FALSE;

    *next_byte = stream->image[stream->offset++];
    return TRUE;
}
