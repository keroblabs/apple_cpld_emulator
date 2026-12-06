#include "rom_firmware.h"

#include "embedded.h"
#include "filesys_drv.h"
#include "rom_backing.h"

#include <stdio.h>
#include <string.h>

typedef struct rom_firmware_source_t_
{
    unsigned slot;
    const char *source;
} rom_firmware_source_t;

static const rom_firmware_source_t firmware_sources[] = {
    {7u, "firmware/harddrive/slot7_hdd.asm"},
};

static bool_t rom_firmware_load(const rom_firmware_source_t *firmware)
{
    uint8_t image[ROM_SLOT_SIZE];
    uint8_t *slot_rom;
    const char *source_list[1];
    int result;

    if (firmware == NULL) return FALSE;
    slot_rom = rom_backing_slot_buffer(firmware->slot);
    if (slot_rom == NULL) {
        printf("Slot %u ROM buffer is unavailable.\n", firmware->slot);
        return FALSE;
    }

    memset(image, 0, sizeof(image));
    source_list[0] = firmware->source;
    result = assembler_to_mem(source_list, 1, image, (uint16_t)sizeof(image));
    if (result != Asm_NoError) {
        // A failed reinitialization must not leave an earlier executable image
        // available for startup or export.
        memset(slot_rom, 0, ROM_SLOT_SIZE);
        printf("Slot %u XA assembly failed (%d); firmware was cleared.\n",
               firmware->slot, result);
        return FALSE;
    }

    memcpy(slot_rom, image, sizeof(image));
    return TRUE;
}

bool_t rom_firmware_init(void)
{
    size_t index;

    // A previous successful image must not remain streamable if a current
    // XA source is missing or fails to assemble.
    rom_backing_invalidate();
    filesys_drv_init();
    for (index = 0; index < sizeof(firmware_sources) / sizeof(firmware_sources[0]); ++index) {
        if (!rom_firmware_load(&firmware_sources[index])) return FALSE;
    }
    // Publish only controller-side ROM sources after all XA inputs succeeded.
    // The SRAM device model is initialized separately and never copies these.
    rom_backing_init();
    return TRUE;
}
