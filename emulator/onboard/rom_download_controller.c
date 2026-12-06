#include "rom_download_controller.h"

#include "iomem_controller.h"
#include "rom_download_stream.h"

#include <string.h>

#define ROM_DOWNLOAD_STATUS_OK               0x00u
#define ROM_DOWNLOAD_STATUS_IMAGE_UNAVAILABLE 0x01u
#define ROM_DOWNLOAD_STATUS_MALFORMED_REQUEST 0x05u
#define ROM_DOWNLOAD_ENVELOPE_SIZE            3u

static rom_download_stream_t download_stream;
static uint8_t response_status;
static uint16_t response_length;
static uint16_t response_index;

static uint16_t rom_download_start(uint8_t opcode)
{
    memset(&download_stream, 0, sizeof(download_stream));
    response_status = ROM_DOWNLOAD_STATUS_MALFORMED_REQUEST;
    response_length = 0;
    response_index = 0;
    return opcode == ROM_DOWNLOAD_OPCODE ? 1u : 0u;
}

static void rom_download_receive(uint8_t *request, uint16_t size)
{
    response_status = ROM_DOWNLOAD_STATUS_MALFORMED_REQUEST;
    response_length = 0;
    response_index = 0;

    if (request == NULL || size != 1u || request[0] != ROM_DOWNLOAD_OPCODE) return;

    if (!rom_download_stream_init(&download_stream)) {
        response_status = ROM_DOWNLOAD_STATUS_IMAGE_UNAVAILABLE;
        return;
    }

    response_status = ROM_DOWNLOAD_STATUS_OK;
    response_length = ROM_DOWNLOAD_RESPONSE_LENGTH;
}

static bool_t rom_download_next(uint8_t *next_byte)
{
    if (next_byte == NULL) return FALSE;

    if (response_index == 0u) {
        *next_byte = response_status;
    } else if (response_index == 1u) {
        *next_byte = (uint8_t)(response_length >> 8);
    } else if (response_index == 2u) {
        *next_byte = (uint8_t)response_length;
    } else if (response_status == ROM_DOWNLOAD_STATUS_OK &&
               response_index < ROM_DOWNLOAD_ENVELOPE_SIZE + response_length) {
        if (!rom_download_stream_next(&download_stream, next_byte)) return FALSE;
    } else {
        return FALSE;
    }

    ++response_index;
    return TRUE;
}

static iomem_cmd_t rom_download_command = {
    ROM_DOWNLOAD_OPCODE,
    rom_download_start,
    rom_download_receive,
    rom_download_next,
    NULL
};

bool_t rom_download_controller_init(void)
{
    memset(&download_stream, 0, sizeof(download_stream));
    response_status = ROM_DOWNLOAD_STATUS_MALFORMED_REQUEST;
    response_length = 0;
    response_index = 0;
    return iomem_register_command(&rom_download_command);
}
