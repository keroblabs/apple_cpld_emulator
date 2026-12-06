#include "boot_stage1_controller.h"

#include "boot_stage1_image.h"
#include "boot_stage1_stream.h"
#include "iomem_controller.h"

#include <string.h>

#define BOOT_STAGE1_STATUS_OK          0x00u
#define BOOT_STAGE1_STATUS_UNAVAILABLE  0x01u
#define BOOT_STAGE1_STATUS_MALFORMED    0x05u
#define BOOT_STAGE1_ENVELOPE_SIZE       3u

_Static_assert(sizeof(boot_stage1_image) == BOOT_STAGE1_IMAGE_SIZE,
               "Generated BOOT_STAGE1 image must be exactly 256 bytes");
_Static_assert(BOOT_STAGE1_ORIGIN == 0x0800u,
               "Generated BOOT_STAGE1 image must be linked at MAIN $0800");

static boot_stage1_stream_t stage1_stream;
static const uint8_t *stage1_image = boot_stage1_image;
static uint16_t stage1_image_size = BOOT_STAGE1_SIZE;
static uint8_t response_status;
static uint16_t response_length;
static uint16_t response_index;

static uint16_t boot_stage1_start(uint8_t opcode)
{
    memset(&stage1_stream, 0, sizeof(stage1_stream));
    response_status = BOOT_STAGE1_STATUS_MALFORMED;
    response_length = 0;
    response_index = 0;
    return opcode == BOOT_STAGE1_OPCODE ? 1u : 0u;
}

static void boot_stage1_receive(uint8_t *request, uint16_t size)
{
    response_status = BOOT_STAGE1_STATUS_MALFORMED;
    response_length = 0;
    response_index = 0;

    if (request == NULL || size != 1u || request[0] != BOOT_STAGE1_OPCODE) return;
    if (!boot_stage1_stream_init(&stage1_stream, stage1_image, stage1_image_size)) {
        response_status = BOOT_STAGE1_STATUS_UNAVAILABLE;
        return;
    }

    response_status = BOOT_STAGE1_STATUS_OK;
    response_length = BOOT_STAGE1_RESPONSE_LENGTH;
}

static bool_t boot_stage1_next(uint8_t *next_byte)
{
    if (next_byte == NULL) return FALSE;

    if (response_index == 0u) {
        *next_byte = response_status;
    } else if (response_index == 1u) {
        *next_byte = (uint8_t)(response_length >> 8);
    } else if (response_index == 2u) {
        *next_byte = (uint8_t)response_length;
    } else if (response_status == BOOT_STAGE1_STATUS_OK &&
               response_index < BOOT_STAGE1_ENVELOPE_SIZE + response_length) {
        if (!boot_stage1_stream_next(&stage1_stream, next_byte)) return FALSE;
    } else {
        return FALSE;
    }

    ++response_index;
    return TRUE;
}

static iomem_cmd_t boot_stage1_command = {
    BOOT_STAGE1_OPCODE,
    boot_stage1_start,
    boot_stage1_receive,
    boot_stage1_next,
    NULL
};

bool_t boot_stage1_controller_init(void)
{
    memset(&stage1_stream, 0, sizeof(stage1_stream));
    response_status = BOOT_STAGE1_STATUS_UNAVAILABLE;
    response_length = 0;
    response_index = 0;
    stage1_image = boot_stage1_image;
    stage1_image_size = BOOT_STAGE1_SIZE;
    return iomem_register_command(&boot_stage1_command);
}

#ifdef IOMEM_CONTROLLER_TEST
void boot_stage1_controller_test_set_image(const uint8_t *image,
                                           uint16_t image_size)
{
    stage1_image = image;
    stage1_image_size = image_size;
}
#endif
