// CPLD-FW-0004 synthesized 64-byte Stage 0 overlay and C046 ownership checks.
#include <cstdio>
#include <fstream>
#include <vector>

#include "board_service.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rtl_model.h"

namespace {
static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL boot ROM register: %s\n", message);
    }
}

static uint8_t access(cpld_data_t &cpld, uint16_t address,
                      bool read = true, uint8_t data = 0)
{
    rtl_model_iterate(address, read, data, &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    (void)memory_controller_access(&cpld, address, data);
    return board_service_resolve_data_bus(&cpld);
}

static void run_mode(cpld_mode_t mode, const std::vector<uint8_t> &image)
{
    cpld_data_t cpld{};
    memory_controller_init();
    rtl_model_reset(&cpld, mode);
    mmu_controller_init();

    check(access(cpld, 0xFFFC) == 0xC0 && access(cpld, 0xFFFD) == 0xFF &&
          cpld.MMU.ram_en_n,
          "reset vector is synthesized as FFC0 while overlay owns reads");
    for (unsigned offset = 0; offset < image.size(); ++offset) {
        const uint16_t address = static_cast<uint16_t>(0xFFC0u + offset);
        const uint8_t actual = access(cpld, address);
        if (actual != image[offset] || !cpld.MMU.ram_en_n ||
            !cpld.MMU.bus_rd_n || !cpld.MMU.bus_wr_n ||
            cpld.IOU.data_en_n || cpld.MMU.cpld_driver_enable != 0xFF) {
            std::printf("Stage 0 ROM ownership mismatch at $%04X\n", address);
            ++failures;
        }
        ++checks;
    }

    for (uint16_t address : {0xFF00u, 0xFFBFu}) {
        const uint8_t actual = access(cpld, address);
        check(actual == 0xA0u && !cpld.MMU.ram_en_n &&
              !cpld.MMU.bus_rd_n && cpld.IOU.data_en_n &&
              cpld.MMU.mem_address == (0x7FF00u | (address & 0xFFu)),
              "addresses below $FFC0 read physical SRAM rather than the Stage 0 overlay");
    }

    for (uint16_t address : {0xC044u, 0xC045u}) {
        access(cpld, address, false, 0xA7);
        check(access(cpld, address) == 0 && cpld.IOU.data_en_n &&
              cpld.MMU.cpld_driver_enable == 0,
              "legacy UFM registers do not own DATA");
    }
    access(cpld, 0xC046); // A read cannot release the overlay.
    check(access(cpld, 0xFFFC) == 0xC0 && cpld.MMU.ram_en_n,
          "C046 read leaves synthesized ROM active");

    access(cpld, 0xC046, false, 0);
    const uint8_t poisoned_vector = access(cpld, 0xFFFC);
    check(poisoned_vector == 0xA0u && !cpld.MMU.ram_en_n &&
          cpld.MMU.mem_address == 0x7FFFCu && cpld.IOU.data_en_n,
          "C046 write exposes physical bank-7 SRAM rather than host image bytes");

    rtl_model_reset(&cpld, mode);
    check(access(cpld, 0xFFFC) == 0xC0 && cpld.MMU.ram_en_n,
          "hardware reset re-enables the synthesized production overlay");
}
}

int run_boot_rom_register_tests(const char *path)
{
    std::ifstream input(path);
    std::vector<uint8_t> image;
    unsigned byte = 0;
    while (input >> std::hex >> byte) {
        if (byte > 0xFFu) return 1;
        image.push_back(static_cast<uint8_t>(byte));
    }
    if (!input.eof() || image.size() != 64) {
        std::fprintf(stderr, "Expected generated 64-byte Stage 0 ROM: %s\n", path);
        return 1;
    }

    checks = 0;
    failures = 0;
    run_mode(CPLD_MODE_INTEGRATED, image);
    run_mode(CPLD_MODE_DESKTOP, image);
    std::printf("Synthesized production Stage 0: %u checks, %u failures\n", checks, failures);
    return static_cast<int>(failures);
}
