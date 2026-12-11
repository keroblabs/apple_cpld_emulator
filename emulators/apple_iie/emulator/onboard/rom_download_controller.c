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
#ifdef IOMEM_CONTROLLER_TEST
static rom_download_test_fault_t test_fault;
static uint16_t test_fault_payload_offset;
#endif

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

#ifdef IOMEM_CONTROLLER_TEST
    if (test_fault == ROM_DOWNLOAD_TEST_FAULT_NO_RESPONSE && response_index == 0u)
        return FALSE;
    if (test_fault == ROM_DOWNLOAD_TEST_FAULT_TRUNCATE && response_index >=
        (uint16_t)(ROM_DOWNLOAD_ENVELOPE_SIZE + test_fault_payload_offset))
        return FALSE;
#endif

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

#ifdef IOMEM_CONTROLLER_TEST
    if (test_fault == ROM_DOWNLOAD_TEST_FAULT_STATUS && response_index == 0u) {
        *next_byte = 0x01u;
    } else if (test_fault == ROM_DOWNLOAD_TEST_FAULT_LENGTH && response_index == 2u) {
        *next_byte = (uint8_t)(ROM_DOWNLOAD_RESPONSE_LENGTH - 1u);
    } else if (response_index >= ROM_DOWNLOAD_ENVELOPE_SIZE) {
        const uint16_t payload_offset =
            (uint16_t)(response_index - ROM_DOWNLOAD_ENVELOPE_SIZE);
        if (test_fault == ROM_DOWNLOAD_TEST_FAULT_RECORD && payload_offset == 0u) {
            *next_byte = 0x02u;
        } else if (test_fault == ROM_DOWNLOAD_TEST_FAULT_PAGE_COUNT &&
                   payload_offset == 2u) {
            *next_byte = 0x00u;
        } else if (test_fault == ROM_DOWNLOAD_TEST_FAULT_EARLY_END &&
                   payload_offset == test_fault_payload_offset) {
            *next_byte = 0x00u;
        }
    }
#endif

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
#ifdef IOMEM_CONTROLLER_TEST
    test_fault = ROM_DOWNLOAD_TEST_FAULT_NONE;
    test_fault_payload_offset = 0;
#endif
    return iomem_register_command(&rom_download_command);
}

#ifdef IOMEM_CONTROLLER_TEST
void rom_download_controller_test_set_fault(rom_download_test_fault_t fault,
                                            uint16_t payload_offset)
{
    test_fault = fault;
    test_fault_payload_offset = payload_offset;
}
#endif
