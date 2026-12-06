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
#include "rom_firmware.h"
#include "spi_controller.h"
#include "iomem_controller.h"
#include "rtl_cpu_65816.h"
#include "mmu_controller.h"
#include "test_rom_bank_fixture.h"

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

void test_registers(cpld_mode_t mode, const std::vector<uint8_t> &image)
{
    cpld_data_t cpld{};
    rtl_model_reset(&cpld, mode);
    mmu_controller_init();
    check(test_rom_bank_fixture::write_bank7(cpld) &&
          test_rom_bank_fixture::matches_canonical_image(),
          "legacy boot-ROM register fixture populates bank 7 through real CPU/RTL/SRAM cycles");
    check(access(cpld, 0xFFFC) == 0x00 &&
          access(cpld, 0xFFFD) == 0xFF && cpld.MMU.ram_en_n,
          "reset vector selects direct ROM at FF00 without selecting SRAM");
    for (unsigned i = 0; i < image.size(); ++i) {
        const uint8_t data = access(cpld, static_cast<uint16_t>(0xFF00 + i));
        if (data != image[i] || !cpld.MMU.ram_en_n ||
            !cpld.MMU.bus_rd_n || !cpld.MMU.bus_wr_n ||
            cpld.IOU.data_en_n || cpld.MMU.cpld_driver_enable != 0xFF) {
            std::fprintf(stderr, "Direct ROM byte/ownership mismatch at $%04X\n", 0xFF00 + i);
            ++failures;
        }
    }
    // The old UFM registers must no longer be selected or affect the ROM.
    for (uint16_t address : {0xC044, 0xC045}) {
        access(cpld, address, false, 0xA7);
        check(access(cpld, address) == 0 && cpld.IOU.data_en_n &&
              cpld.MMU.cpld_driver_enable == 0,
              "legacy storage register no longer owns DATA");
    }
    check(access(cpld, 0xFF00) == image[0], "legacy register accesses do not affect ROM");
    access(cpld, 0xC046); // reads must not release the overlay
    check(access(cpld, 0xFFFC) == 0x00 && cpld.MMU.ram_en_n,
          "only a C046 write releases overlay");
    access(cpld, 0xC046, false);
    check(access(cpld, 0xFFFC) == rom_backing_read(0xFFFC, nullptr) &&
          access(cpld, 0xFFFD) == rom_backing_read(0xFFFD, nullptr),
          "POC handoff reads the Apple vectors from physical SRAM bank 7");
    check(!cpld.MMU.ram_en_n && cpld.MMU.mem_address == 0x7FFFD &&
          cpld.MMU.ram_driver_valid && cpld.IOU.data_en_n,
          "SRAM owns DATA after handoff at the translated ROM-bank address");
    rtl_model_reset(&cpld, mode);
    check(access(cpld, 0xFFFC) == 0x00 && cpld.MMU.ram_en_n,
          "reset restores direct ROM overlay");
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
    check(test_rom_bank_fixture::write_bank7(cpld) &&
          test_rom_bank_fixture::matches_canonical_image(),
          "legacy boot-ROM CPU fixture populates bank 7 through real CPU/RTL/SRAM cycles");
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    // Capture the original MAIN SRAM page through the real bus.
    uint8_t before[256];
    for (unsigned i = 0; i < 256; ++i)
        before[i] = access(cpld, static_cast<uint16_t>(0x0800 + i));
    bool printed = false;
    bool early_page_write = false;
    for (unsigned i = 0; i < 50000; ++i) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        if (!cpld.MMU.cpu_rw && !cpld.MMU.bus_wr_n &&
            cpld.MMU.mem_address >= 0x0800 && cpld.MMU.mem_address <= 0x08FF)
            early_page_write = true;
        if (cpld.MMU.cpu_address == 0x040E && !cpld.MMU.cpu_rw &&
            !cpld.MMU.bus_wr_n && cpld.MMU.data_in == 0xCB) {
            printed = true;
            break;
        }
    }
    check(printed, "CPU reset executed diagnostic directly in synthesized ROM");
    check(!early_page_write, "no SRAM page copy before diagnostic");
    check(cpu.regs.pc >= 0xFF00, "diagnostic executes in ROM");
    if (!printed) {
        std::fprintf(stderr, "Diagnostic did not reach screen marker: PC=$%04X\n",
                     static_cast<unsigned>(cpu.regs.pc));
        return;
    }
    for (unsigned i = 0; i < image.size(); ++i)
        if (access(cpld, static_cast<uint16_t>(0x0800 + i)) != before[i]) {
            std::fprintf(stderr, "Unexpected pre-handoff SRAM change at $%04X\n", 0x0800 + i);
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
    check(handed_off, "six-byte SRAM trampoline releases overlay and jumps via Apple vector");
    const uint8_t trampoline[] = {0x9C, 0x46, 0xC0, 0x6C, 0xFC, 0xFF};
    for (unsigned i = 0; i < 256; ++i)
        check(access(cpld, static_cast<uint16_t>(0x0800 + i)) ==
              (i < sizeof(trampoline) ? trampoline[i] : before[i]),
              "only six trampoline bytes are copied into SRAM");
    std::printf("Direct boot ROM CPU mode %u: %s\n", static_cast<unsigned>(mode),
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
        std::fprintf(stderr, "Expected direct 256-byte ROM hex image: %s\n", path);
        return 1;
    }
    failures = 0;
    check(rom_firmware_init() != FALSE,
          "prepare the canonical controller-side image for isolated legacy boot-ROM checks");
    memory_controller_init();
    for (auto mode : {CPLD_MODE_INTEGRATED, CPLD_MODE_DESKTOP}) {
        test_registers(mode, image);
        test_cpu(mode, image);
    }
    std::printf("Direct boot ROM POC: %u failures\n", failures);
    return failures != 0;
}
