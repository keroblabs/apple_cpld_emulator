// Proof of concept: real CPU, RTL pins and physical SRAM model.
// No direct writes to SRAM and no host-side firmware injection.
#include <cstdio>
#include <fstream>
#include <vector>
#include <iomanip>
#include "rtl_model.h"
#include "rtl_interface.h"
#include "board_service.h"
#include "memory_controller.h"
#include "rom_backing.h"
#include "spi_controller.h"
#include "iomem_controller.h"
#include "rtl_cpu_65816.h"
#include "mmu_controller.h"

namespace {
unsigned failures;
void check(bool ok, const char *message)
{
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL boot storage: %s\n", message);
    }
}

uint8_t access(cpld_data_t &cpld, uint16_t address, bool read = true,
               uint8_t data = 0)
{
    rtl_model_iterate(address, read, data, &cpld.MMU, &cpld.IOU);
    (void)memory_controller_access(&cpld, address, data);
    return board_service_resolve_data_bus(&cpld);
}

bool ready(cpld_data_t &cpld)
{
    for (unsigned i = 0; i < 16; ++i)
        if (access(cpld, 0xC044) == 0x80) return true;
    return false;
}

void test_registers(cpld_mode_t mode, const std::vector<uint8_t> &image)
{
    cpld_data_t cpld{};
    rtl_model_reset(&cpld, mode);
    check(access(cpld, 0xFFFC) == 0xE0 &&
          access(cpld, 0xFFFD) == 0xFF, "reset vector selects synthesized ROM");
    check(access(cpld, 0xC044) == 0, "reader idle following reset");
    access(cpld, 0xC044, false, 0xA7);
    check(access(cpld, 0xC044) == 0, "nonzero initialization value starts a delayed read");
    check(access(cpld, 0xC045) == 0, "premature data read is inert");
    check(ready(cpld), "initial byte becomes ready");
    check(access(cpld, 0xC044) == 0x80, "status read does not consume byte");
    access(cpld, 0xC045, false, 0xFF);
    check(access(cpld, 0xC045) == image[0], "data write is ignored");
    access(cpld, 0xC044, false, 0x00);
    access(cpld, 0xC044, false, 0xFF);
    check(ready(cpld), "restart during in-flight read succeeds");
    // Complete a full sequential transfer with no CPU-side address setup.
    for (unsigned i = 0; i < image.size(); ++i) {
        if (!ready(cpld)) {
            check(false, "timed out waiting for payload byte");
            break;
        }
        if (access(cpld, 0xC045) != image[i]) {
            std::fprintf(stderr, "Byte mismatch at %u\n", i);
            ++failures;
        }
    }
    check(!ready(cpld), "finite POC backend stops at byte 255, no wrap");
    access(cpld, 0xC044, false, 0x55);
    check(ready(cpld) && access(cpld, 0xC045) == image[0],
          "initialization restarts exhausted reader");
    access(cpld, 0xC046, false);
    check(access(cpld, 0xFFFC) == rom_backing_read(0xFFFC, nullptr) &&
          access(cpld, 0xFFFD) == rom_backing_read(0xFFFD, nullptr),
          "POC handoff restores original flash vectors");
    check(access(cpld, 0xC044) == 0 && cpld.IOU.data_en_n,
          "bootstrap registers release internal DATA ownership");
}

void test_cpu(cpld_mode_t mode, const std::vector<uint8_t> &image)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    memory_controller_init();
    rtl_model_reset(&cpld, mode);
    mmu_controller_init();
    spi_controller_init();
    iomem_controller_init();
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    bool printed = false;
    for (unsigned i = 0; i < 50000; ++i) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        if (cpld.MMU.cpu_address == 0x040E && !cpld.MMU.cpu_rw &&
            !cpld.MMU.bus_wr_n && cpld.MMU.data_in == 0xCB) {
            printed = true;
            break;
        }
    }
    check(printed, "CPU reset executed downloaded diagnostic through actual bus");
    if (!printed) {
        std::fprintf(stderr, "Diagnostic did not reach screen marker: PC=$%04X\n",
                     static_cast<unsigned>(cpu.regs.pc));
        return;
    }
    for (unsigned i = 0; i < image.size(); ++i)
        if (access(cpld, static_cast<uint16_t>(0x0800 + i)) != image[i]) {
            std::fprintf(stderr, "SRAM differs at $%04X\n", 0x0800 + i);
            ++failures;
        }
    const char message[] = "BOOT STORAGE OK";
    for (unsigned i = 0; i < sizeof(message)-1; ++i)
        check(access(cpld, static_cast<uint16_t>(0x0400 + i)) ==
              (static_cast<uint8_t>(message[i]) | 0x80), "screen message byte");
    // Post a real keyboard byte through SPI. This exercises the optional
    // diagnostic handoff without setting a PC or modifying the SRAM.
    uint8_t id = 0;
    check(spi_controller_data_start(SPI_REGISTER_KEYBOARD, 0x20, &id),
          "keyboard SPI request enqueued");
    const uint16_t apple_vector = rom_backing_read(0xFFFC, nullptr) |
                                  (rom_backing_read(0xFFFD, nullptr) << 8);
    bool handed_off = false;
    for (unsigned i = 0; i < 20000; ++i) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        if (cpu.regs.pc == apple_vector && cpu.exec_state == Exec_State_Fetch) {
            handed_off = true;
            break;
        }
    }
    check(handed_off, "downloaded diagnostic releases overlay and jumps via Apple vector");
    std::printf("Boot storage CPU mode %u: %s\n", static_cast<unsigned>(mode),
                printed && handed_off ? "executed and handed off" : "failed");
}
}

int run_boot_storage_poc(const char *path)
{
    std::ifstream input(path);
    std::vector<uint8_t> image;
    unsigned byte;
    while (input >> std::hex >> byte) {
        if (byte > 255) return 1;
        image.push_back(static_cast<uint8_t>(byte));
    }
    if (!input.eof() || image.size() != 256) {
        std::fprintf(stderr, "Expected 256-byte hex image: %s\n", path);
        return 1;
    }
    failures = 0;
    memory_controller_init();
    for (auto mode : {CPLD_MODE_INTEGRATED, CPLD_MODE_DESKTOP}) {
        test_registers(mode, image);
        test_cpu(mode, image);
    }
    std::printf("Boot storage POC: %u failures\n", failures);
    return failures != 0;
}
