#include "rom_download_stream.h"

#include <string.h>

typedef struct rom_download_record_t_
{
    uint8_t header[3];
    uint32_t image_offset;
    uint32_t data_size;
} rom_download_record_t;

// Source offsets use the canonical prepared image layout. They intentionally
// match the physical bank-7 byte offsets, but the host never translates or
// writes a destination address.
static const rom_download_record_t records[ROM_DOWNLOAD_RECORD_COUNT] = {
    {{0x01, 0x10, 0x10}, 0x01000u, 0x01000u},
    {{0x01, 0x20, 0x10}, 0x02000u, 0x01000u},
    {{0x01, 0x40, 0x40}, 0x04000u, 0x04000u},
    {{0x01, 0x80, 0x40}, 0x08000u, 0x04000u},
    {{0x09, 0xD0, 0x10}, 0x0C000u, 0x01000u},
    {{0x01, 0xD0, 0x30}, 0x0D000u, 0x03000u},
};

static bool_t rom_download_records_valid(const uint8_t *image)
{
    uint32_t total_data = 0;
    uint32_t total_payload = 1; // final END byte

    if (image == NULL) return FALSE;
    for (uint8_t index = 0; index < ROM_DOWNLOAD_RECORD_COUNT; ++index) {
        const rom_download_record_t *record = &records[index];
        const uint32_t pages = record->header[2];
        if (pages == 0 || record->data_size != pages * 256u ||
            record->image_offset > ROM_BACKING_SIZE ||
            record->data_size > ROM_BACKING_SIZE - record->image_offset) {
            return FALSE;
        }
        total_data += record->data_size;
        total_payload += sizeof(record->header) + record->data_size;
    }
    return total_data == ROM_DOWNLOAD_DATA_SIZE &&
           total_payload == ROM_DOWNLOAD_PAYLOAD_SIZE &&
           total_payload == ROM_DOWNLOAD_RESPONSE_LENGTH;
}

bool_t rom_download_stream_init(rom_download_stream_t *stream)
{
    const uint8_t *image;

    if (stream == NULL) return FALSE;
    memset(stream, 0, sizeof(*stream));
    image = rom_backing_data();
    if (!rom_download_records_valid(image)) return FALSE;

    stream->image = image;
    stream->initialized = TRUE;
    return TRUE;
}

bool_t rom_download_stream_next(rom_download_stream_t *stream,
                                uint8_t *next_byte)
{
    const rom_download_record_t *record;

    if (stream == NULL || next_byte == NULL || !stream->initialized) return FALSE;

    while (stream->record_index < ROM_DOWNLOAD_RECORD_COUNT) {
        record = &records[stream->record_index];
        if (stream->record_offset < sizeof(record->header)) {
            *next_byte = record->header[stream->record_offset++];
            return TRUE;
        }
        if (stream->record_offset < sizeof(record->header) + record->data_size) {
            const uint32_t data_offset = stream->record_offset - sizeof(record->header);
            *next_byte = stream->image[record->image_offset + data_offset];
            ++stream->record_offset;
            return TRUE;
        }
        ++stream->record_index;
        stream->record_offset = 0;
    }

    if (!stream->end_sent) {
        *next_byte = 0x00;
        stream->end_sent = TRUE;
        return TRUE;
    }
    return FALSE;
}
