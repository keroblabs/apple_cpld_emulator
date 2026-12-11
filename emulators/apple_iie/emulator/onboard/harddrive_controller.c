#include "harddrive_controller.h"

#include "filesys_drv.h"
#include "iomem_controller.h"

//////////////////////////////////////////////////////////////////////////////////////

#define HDD_IMAGE_HANDLER       "harddrive/hdd_01.bin"
#define HDD_BLOCK_SIZE          512u
#define HDD_STATUS_OPCODE       0x40u
#define HDD_READ_OPCODE         0x41u
#define HDD_WRITE_OPCODE        0x42u
#define HDD_RESPONSE_CAPACITY   (HDD_BLOCK_SIZE + 3u)

#define HDD_STATUS_OK           0x00u
#define HDD_STATUS_BAD_UNIT     0x01u
#define HDD_STATUS_OUT_OF_RANGE 0x02u
#define HDD_STATUS_IO_ERROR     0x03u
#define HDD_STATUS_WRITE_PROTECT 0x04u
#define HDD_STATUS_MALFORMED    0x05u

static uint8_t response[HDD_RESPONSE_CAPACITY];
static uint16_t response_size;
static uint16_t response_index;

//////////////////////////////////////////////////////////////////////////////////////

static void harddrive_set_response(uint8_t status, const uint8_t *payload, uint16_t payload_size)
{
    response[0] = status;
    response[1] = (uint8_t)(payload_size >> 8);
    response[2] = (uint8_t)payload_size;
    if (payload_size != 0 && payload != NULL) {
        memcpy(&response[3], payload, payload_size);
    }
    response_size = (uint16_t)(payload_size + 3u);
    response_index = 0;
}

static void harddrive_set_error(uint8_t status)
{
    harddrive_set_response(status, NULL, 0);
}

static filesys_drv_result_t harddrive_get_geometry(uint32_t *block_count)
{
    uint32_t image_size = 0;
    const filesys_drv_result_t result = filesys_drv_image_access_checked(
        HDD_IMAGE_HANDLER, Disc_Mode_Size, 0, NULL, 0, &image_size);

    if (result != FILESYS_DRV_OK) return result;
    if (image_size == 0 || image_size % HDD_BLOCK_SIZE != 0) return FILESYS_DRV_IO_ERROR;

    *block_count = image_size / HDD_BLOCK_SIZE;
    if (*block_count == 0 || *block_count > UINT16_MAX) return FILESYS_DRV_IO_ERROR;
    return FILESYS_DRV_OK;
}

static uint16_t harddrive_start(uint8_t opcode)
{
    response_size = 0;
    response_index = 0;

    switch (opcode) {
        case HDD_STATUS_OPCODE: return 2;
        case HDD_READ_OPCODE: return 4;
        case HDD_WRITE_OPCODE: return 4u + HDD_BLOCK_SIZE;
        default: return 0;
    }
}

static void harddrive_receive(uint8_t *request, uint16_t size)
{
    uint32_t block_count;
    uint32_t transferred = 0;
    uint16_t block;
    uint32_t offset;
    bool_t writable = FALSE;
    filesys_drv_result_t result;

    if (request == NULL || size == 0) {
        harddrive_set_error(HDD_STATUS_MALFORMED);
        return;
    }

    switch (request[0]) {
        case HDD_STATUS_OPCODE: {
            uint8_t payload[3];
            if (size != 2) {
                harddrive_set_error(HDD_STATUS_MALFORMED);
                return;
            }
            if (request[1] != 0) {
                harddrive_set_error(HDD_STATUS_BAD_UNIT);
                return;
            }

            result = harddrive_get_geometry(&block_count);
            if (result != FILESYS_DRV_OK) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }
            result = filesys_drv_image_is_writable(HDD_IMAGE_HANDLER, &writable);
            if (result != FILESYS_DRV_OK) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }

            payload[0] = (uint8_t)block_count;
            payload[1] = (uint8_t)(block_count >> 8);
            payload[2] = writable ? 0x01u : 0x00u;
            harddrive_set_response(HDD_STATUS_OK, payload, sizeof(payload));
            return;
        }

        case HDD_READ_OPCODE:
            if (size != 4) {
                harddrive_set_error(HDD_STATUS_MALFORMED);
                return;
            }
            if (request[1] != 0) {
                harddrive_set_error(HDD_STATUS_BAD_UNIT);
                return;
            }
            block = (uint16_t)request[2] | ((uint16_t)request[3] << 8);
            result = harddrive_get_geometry(&block_count);
            if (result != FILESYS_DRV_OK) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }
            if ((uint32_t)block >= block_count) {
                harddrive_set_error(HDD_STATUS_OUT_OF_RANGE);
                return;
            }
            offset = (uint32_t)block * HDD_BLOCK_SIZE;
            result = filesys_drv_image_access_checked(HDD_IMAGE_HANDLER,
                                                      Disc_Mode_Read,
                                                      offset,
                                                      &response[3],
                                                      HDD_BLOCK_SIZE,
                                                      &transferred);
            if (result != FILESYS_DRV_OK || transferred != HDD_BLOCK_SIZE) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }
            response[0] = HDD_STATUS_OK;
            response[1] = (uint8_t)(HDD_BLOCK_SIZE >> 8);
            response[2] = (uint8_t)HDD_BLOCK_SIZE;
            response_size = HDD_RESPONSE_CAPACITY;
            response_index = 0;
            return;

        case HDD_WRITE_OPCODE:
            if (size != 4u + HDD_BLOCK_SIZE) {
                harddrive_set_error(HDD_STATUS_MALFORMED);
                return;
            }
            if (request[1] != 0) {
                harddrive_set_error(HDD_STATUS_BAD_UNIT);
                return;
            }
            block = (uint16_t)request[2] | ((uint16_t)request[3] << 8);
            result = harddrive_get_geometry(&block_count);
            if (result != FILESYS_DRV_OK) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }
            if ((uint32_t)block >= block_count) {
                harddrive_set_error(HDD_STATUS_OUT_OF_RANGE);
                return;
            }
            result = filesys_drv_image_is_writable(HDD_IMAGE_HANDLER, &writable);
            if (result != FILESYS_DRV_OK) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
                return;
            }
            if (!writable) {
                harddrive_set_error(HDD_STATUS_WRITE_PROTECT);
                return;
            }

            offset = (uint32_t)block * HDD_BLOCK_SIZE;
            result = filesys_drv_image_access_checked(HDD_IMAGE_HANDLER,
                                                      Disc_Mode_Write,
                                                      offset,
                                                      &request[4],
                                                      HDD_BLOCK_SIZE,
                                                      &transferred);
            if (result == FILESYS_DRV_WRITE_PROTECTED) {
                harddrive_set_error(HDD_STATUS_WRITE_PROTECT);
            } else if (result != FILESYS_DRV_OK || transferred != HDD_BLOCK_SIZE) {
                harddrive_set_error(HDD_STATUS_IO_ERROR);
            } else {
                harddrive_set_response(HDD_STATUS_OK, NULL, 0);
            }
            return;

        default:
            harddrive_set_error(HDD_STATUS_MALFORMED);
            return;
    }
}

static bool_t harddrive_transmit(uint8_t *next_byte)
{
    if (next_byte == NULL || response_index >= response_size) return FALSE;
    *next_byte = response[response_index++];
    return TRUE;
}

static iomem_cmd_t status_command = {
    .command = HDD_STATUS_OPCODE,
    .start_func = harddrive_start,
    .data_rx_func = harddrive_receive,
    .data_tx_func = harddrive_transmit,
    .p_next = NULL
};

static iomem_cmd_t read_command = {
    .command = HDD_READ_OPCODE,
    .start_func = harddrive_start,
    .data_rx_func = harddrive_receive,
    .data_tx_func = harddrive_transmit,
    .p_next = NULL
};

static iomem_cmd_t write_command = {
    .command = HDD_WRITE_OPCODE,
    .start_func = harddrive_start,
    .data_rx_func = harddrive_receive,
    .data_tx_func = harddrive_transmit,
    .p_next = NULL
};

bool_t harddrive_controller_init(void)
{
    return iomem_register_command(&status_command) &&
           iomem_register_command(&read_command) &&
           iomem_register_command(&write_command);
}
