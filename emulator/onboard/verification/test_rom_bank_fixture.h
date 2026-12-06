#ifndef TEST_ROM_BANK_FIXTURE_H
#define TEST_ROM_BANK_FIXTURE_H

// Legacy ROM/MMU regressions need populated bank 7 but must not depend on
// production startup seeding. This isolated fixture writes the canonical
// controller image through CPU-visible soft switches and the consolidated
// RTL/SRAM bus. Production boot acceptance tests do not call it.

#include <cstdint>

#include "board_service.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rom_backing.h"
#include "rtl_model.h"

namespace test_rom_bank_fixture {

inline bool cpu_cycle(cpld_data_t &cpld, uint16_t address, bool read,
                      uint8_t data = 0)
{
    const bool_t valid = rtl_model_iterate(address, read, data,
                                           &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    if (valid) mmu_controller_access(address, data, read);
    (void)memory_controller_access(&cpld, address, data);
    (void)board_service_resolve_data_bus(&cpld);
    return valid != FALSE;
}

inline bool write_bank7(cpld_data_t &cpld)
{
    const uint8_t *image = rom_backing_data();
    if (image == nullptr) return false;

    const auto write = [&cpld](uint16_t address, uint8_t value) {
        return cpu_cycle(cpld, address, false, value);
    };
    const auto set = [&write](uint16_t address, uint8_t value = 0) {
        return write(address, value);
    };

    // Select AUX6 only while the bootstrap overlay is active. These are the
    // same CPU soft switches and physical pins used by the real loader.
    if (!set(0xC000) || !set(0xC002) || !set(0xC004) || !set(0xC008) ||
        !set(0xC073, 6) || !set(0xC009) || !set(0xC005)) return false;

    // Ordinary and zero-page bank-7 bytes use CPU addresses 0000-BFFF.
    for (uint32_t address = 0; address < 0xC000u; ++address) {
        if (!write(static_cast<uint16_t>(address), image[address])) return false;
    }

    // The C000-CFFF image segment is reached through LC bank 1 at D000.
    if (!set(0xC089) || !set(0xC089)) return false;
    for (uint32_t offset = 0; offset < 0x1000u; ++offset) {
        if (!write(static_cast<uint16_t>(0xD000u + offset),
                   image[0xC000u + offset])) return false;
    }

    // LC bank 2 maps D000-DFFF, followed by the ordinary upper LC range.
    if (!set(0xC081) || !set(0xC081)) return false;
    for (uint32_t offset = 0; offset < 0x1000u; ++offset) {
        if (!write(static_cast<uint16_t>(0xD000u + offset),
                   image[0xD000u + offset])) return false;
    }
    for (uint32_t address = 0xE000u; address < 0x10000u; ++address) {
        if (!write(static_cast<uint16_t>(address), image[address])) return false;
    }

    // Restore the normal MAIN mapping and disable language-card writes.
    return set(0xC082) && set(0xC082) && set(0xC073, 0) &&
           set(0xC004) && set(0xC002) && set(0xC008);
}

inline bool matches_canonical_image(void)
{
    const uint8_t *image = rom_backing_data();
    if (image == nullptr) return false;
    for (uint32_t offset = 0; offset < 0x10000u; ++offset) {
        uint8_t actual = 0;
        if (!memory_controller_inspect_physical(0x70000u + offset, &actual) ||
            actual != image[offset]) return false;
    }
    return true;
}

inline bool release_overlay(cpld_data_t &cpld)
{
    // Legacy peripheral regressions start from an explicitly seeded test
    // image. Retire the synthesized bootstrap only through its real CPU bus
    // cycle; production cold-boot acceptance never calls this fixture.
    return cpu_cycle(cpld, 0xC046, false, 0);
}

inline bool write_handoff_trampoline(cpld_data_t &cpld)
{
    static constexpr uint8_t bytes[] = {0x9C, 0x46, 0xC0, 0x6C, 0xFC, 0xFF};
    for (uint16_t offset = 0; offset < sizeof(bytes); ++offset) {
        if (!cpu_cycle(cpld, static_cast<uint16_t>(0x0800u + offset), false,
                       bytes[offset])) return false;
    }
    return true;
}

} // namespace test_rom_bank_fixture

#endif
