// Run slot-7 boot and diagnostics with real 65C02 execution through the
// default consolidated RTL model and the production C0Fx/SPI HDD transport.
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <vector>

#include "disc_drive.h"
#include "external_card_fixture.h"
#include "filesys_drv.h"
#include "iomem_controller.h"
#include "keyboard_controller.h"
#include "memory_controller.h"
#include "onboard_transport.h"
#include "rom_backing.h"
#include "rom_firmware.h"
#include "rtl_model.h"
#include "spi_controller.h"
#include "board_service.h"
#include "test_input_driver.h"
#include "test_rom_bank_fixture.h"

extern "C" {
void filesys_drv_test_limit_next_write(uint32_t max_bytes);
}

extern "C" {
#include "embedded.h"
#include "mmu_controller.h"
#include "sw_switch.h"
#include "rtl_cpu_65816.h"
uint64_t system_timer_get_us(void)
{
    return 0;
}
void tthread_sleep_usecs(int usecs)
{
    (void)usecs;
}
void *tthread_mutex_init(void)
{
    static int test_mutex;
    return &test_mutex;
}
void tthread_mutex_lock(void *mutex)
{
    (void)mutex;
}
void tthread_mutex_unlock(void *mutex)
{
    (void)mutex;
}
}

#define HDD_BLOCK_SIZE 512u
#define TEST_TRANSPORT_LOCK 0xA5u
#define TEST_TRANSPORT_LOCK_HI 0x5Au
#define TEST_TRANSPORT_CLEAR_HI 0xFFu

static unsigned checks;
static unsigned failures;
static uint32_t test_board_service_cycles;
static unsigned test_cpu_c0f1_writes;
static unsigned test_cpu_c0f2_reads;
static bool test_last_c0f1_write;
static bool test_last_c0f2_read;
static unsigned test_cpu_fault_threshold;
static uint64_t test_cpu_fault_cycle;
static enum {
    CPU_FAULT_NONE,
    CPU_FAULT_AFTER_WRITE,
    CPU_FAULT_AFTER_READ
} test_cpu_fault_mode;
static bool test_cpu_fault_active;

static void test_keyboard_type(const char *text)
{
    if (text == nullptr) {
        test_input_driver_clear();
    } else {
        test_input_driver_set(reinterpret_cast<const uint8_t *>(text), std::strlen(text));
    }
    test_board_service_cycles = 0;
}

static bool test_keyboard_pending(void)
{
    return test_input_driver_has_data() != 0;
}

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

static bool mkdir_if_missing(const std::string &path)
{
    return mkdir(path.c_str(), 0777) == 0 || errno == EEXIST;
}

static bool copy_file(const std::string &source, const std::string &destination)
{
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (!input || !output) return false;
    output << input.rdbuf();
    output.close();
    return !input.bad() && !output.fail();
}

static uint64_t file_size(const std::string &path)
{
    struct stat info{};
    return stat(path.c_str(), &info) == 0 ? static_cast<uint64_t>(info.st_size) : UINT64_MAX;
}

static bool read_bytes(const std::string &path, uint32_t offset,
                       uint8_t *destination, size_t size)
{
    std::ifstream input(path, std::ios::binary);
    if (!input || destination == nullptr) return false;
    input.seekg(static_cast<std::streamoff>(offset));
    input.read(reinterpret_cast<char *>(destination), static_cast<std::streamsize>(size));
    return input.gcount() == static_cast<std::streamsize>(size) && !input.bad();
}

static uint8_t ram_read(uint32_t address)
{
    if (address >= RAM_MEMORY_SIZE) {
        ++failures;
        std::printf("FAIL: test RAM access address $%05X is out of range\n", address);
        return 0;
    }
    cpld_data_t bus{};
    bus.MMU.bus_rd_n = FALSE;
    bus.MMU.bus_wr_n = TRUE;
    bus.MMU.ram_en_n = FALSE;
    bus.IOU.data_en_n = TRUE;
    bus.MMU.mem_address = address;
    return memory_controller_access(&bus, address, 0);
}

static bool ram_write(uint32_t address, uint8_t value)
{
    if (address >= RAM_MEMORY_SIZE) return false;
    cpld_data_t bus{};
    bus.MMU.bus_rd_n = TRUE;
    bus.MMU.bus_wr_n = FALSE;
    bus.MMU.ram_en_n = FALSE;
    bus.IOU.data_en_n = TRUE;
    bus.MMU.mem_address = address;
    (void)memory_controller_access(&bus, address, value);
    return true;
}

static std::vector<std::string> screen_rows(void)
{
    const bool eighty_column = mmu_controller_read_sw_switch(SW_80COL) != 0;
    const uint16_t page_base = mmu_controller_read_sw_switch(SW_PAGE2) ? 0x0800 : 0x0400;
    std::vector<std::string> rows;
    rows.reserve(eighty_column ? 48u : 24u);
    const auto screen_char = [](uint8_t value) {
        value &= 0x7Fu;
        return value >= 0x20 && value <= 0x7E ? static_cast<char>(value) : ' ';
    };
    for (unsigned row = 0; row < 24; ++row) {
        const uint16_t base = static_cast<uint16_t>(page_base +
            ((row & 7u) * 0x80u) + ((row >> 3u) * 0x28u));
        std::string main_first;
        std::string aux_first;
        main_first.reserve(eighty_column ? 80u : 40u);
        aux_first.reserve(80u);
        for (unsigned column = 0; column < 40; ++column) {
            const uint16_t pair = mmu_controller_read_16(base + column);
            const char main_char = screen_char(static_cast<uint8_t>(pair));
            const char aux_char = screen_char(static_cast<uint8_t>(pair >> 8));
            if (eighty_column) {
                main_first += main_char;
                main_first += aux_char;
                aux_first += aux_char;
                aux_first += main_char;
            } else {
                main_first += main_char;
            }
        }
        rows.push_back(std::move(main_first));
        if (eighty_column) rows.push_back(std::move(aux_first));
    }
    return rows;
}

static bool rows_contain_text(const std::vector<std::string> &rows, const char *text)
{
    if (text == nullptr || text[0] == '\0') return false;
    return std::any_of(rows.begin(), rows.end(), [text](const std::string &row) {
        return row.find(text) != std::string::npos;
    });
}

static bool screen_contains_prompt(void)
{
    const auto rows = screen_rows();
    return std::any_of(rows.begin(), rows.end(), [](const std::string &row) {
        return row.find(']') != std::string::npos;
    });
}

static size_t find_prompt_row(const std::vector<std::string> &rows)
{
    for (size_t row = 0; row < rows.size(); ++row) {
        const size_t marker = rows[row].find(']');
        if (marker == std::string::npos) continue;
        if (rows[row].find_first_not_of(' ') < marker) continue;
        if (rows[row].find_first_not_of(' ', marker + 1) != std::string::npos) continue;
        return row;
    }
    return rows.size();
}

static bool cpu_step(rtl_access_t &cpu, cpld_data_t &cpld,
                     const slot_bus_device_t *external = nullptr);

static void cpu_board_init(rtl_access_t &cpu, cpld_data_t &cpld,
                           cpld_mode_t mode)
{
    test_keyboard_type(nullptr);
    test_cpu_c0f1_writes = 0;
    test_cpu_c0f2_reads = 0;
    test_last_c0f1_write = false;
    test_last_c0f2_read = false;
    test_cpu_fault_threshold = 0;
    test_cpu_fault_cycle = 0;
    test_cpu_fault_mode = CPU_FAULT_NONE;
    test_cpu_fault_active = false;
    std::memset(&cpu, 0, sizeof(cpu));
    rtl_model_reset(&cpld, mode);
    if (!onboard_transport_startup(&cpld)) {
        check(false, "production controller startup completes before CPU execution");
    }
    mmu_controller_init();
    rom_backing_init();
    check(test_rom_bank_fixture::write_bank7(cpld) &&
          test_rom_bank_fixture::matches_canonical_image(),
          "legacy CPU fixture prepares bank 7 only through CPU-visible RTL/SRAM bus cycles");
    check(test_rom_bank_fixture::release_overlay(cpld) &&
          test_rom_bank_fixture::write_handoff_trampoline(cpld),
          "legacy Apple-ROM fixture releases overlay via C046 and prepares MAIN trampoline over RTL bus");

    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Reset;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
}

static void cpu_init(rtl_access_t &cpu, cpld_data_t &cpld, uint16_t entry,
                     cpld_mode_t mode = CPLD_MODE_INTEGRATED)
{
    cpu_board_init(cpu, cpld, mode);

    // Focused peripheral tests use an isolated bank-7 image fixture. Their
    // production boot path is covered separately by test_rom_bootloader.cpp.
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    cpu.regs.pc = entry;
    cpu.exec_state = Exec_State_Fetch;
}

static void cpu_init_reset(rtl_access_t &cpu, cpld_data_t &cpld,
                           cpld_mode_t mode = CPLD_MODE_INTEGRATED)
{
    // This is a legacy Apple-ROM/peripheral regression fixture, not a cold
    // bootstrap test. Bank 7 is explicitly prepared through RTL bus cycles;
    // release the ROM overlay through the real C046 bus before CPU reset.
    cpu_board_init(cpu, cpld, mode);
}

static bool cpu_step(rtl_access_t &cpu, cpld_data_t &cpld, const slot_bus_device_t *external)
{
    board_service_cpu_cycle(&cpu, &cpld, external);
    const bool c0f1_write = cpld.MMU.cpu_address == 0xC0F1 && !cpld.MMU.cpu_rw;
    const bool c0f2_read = cpld.MMU.cpu_address == 0xC0F2 && cpld.MMU.cpu_rw;
    if (c0f1_write && !test_last_c0f1_write) {
        ++test_cpu_c0f1_writes;
        if (test_cpu_fault_mode == CPU_FAULT_AFTER_WRITE &&
            test_cpu_c0f1_writes >= test_cpu_fault_threshold) {
            test_cpu_fault_active = true;
            test_cpu_fault_cycle = cpu.cpu_cycles;
        }
    }
    if (c0f2_read && !test_last_c0f2_read) {
        ++test_cpu_c0f2_reads;
        if (test_cpu_fault_mode == CPU_FAULT_AFTER_READ &&
            test_cpu_c0f2_reads >= test_cpu_fault_threshold) {
            test_cpu_fault_active = true;
            test_cpu_fault_cycle = cpu.cpu_cycles;
        }
    }
    test_last_c0f1_write = c0f1_write;
    test_last_c0f2_read = c0f2_read;
    if (test_cpu_fault_active) {
        // Hold the external SPI side before a new transfer can start. The IOMEM
        // producer and firmware continue through the production path, but no
        // response is fabricated after this verification fault point.
        cpld.IOU.spi_pending = TRUE;
        cpld.IOU.spi_slave_state = SPI_SLAVE_STATE_RESET_LOW;
        cpld.IOU.spi_bit_index = 12;
        cpld.IOU.spi_clock_div = 0;
    }
    if (++test_board_service_cycles == 5) {
        test_board_service_cycles = 0;
        keyboard_controller_process();
    }
    return cpu.cpu_halt == CPU_HALT_NONE;
}

static bool open_basic_from_prodos_selector(rtl_access_t &cpu, cpld_data_t &cpld)
{
    // The supplied volume lists PRODOS first and BASIC second. Use the
    // selector's ordinary Down and Return keys to enter the BASIC directory.
    test_keyboard_type("\x0A\r");
    bool opened_directory = false;
    for (unsigned step = 0; step < 1000000 && cpu_step(cpu, cpld); ++step) {
        if ((step & 0x7F) != 0 || test_keyboard_pending()) continue;
        const auto rows = screen_rows();
        if (rows_contain_text(rows, "/HDD/BASIC/") && rows_contain_text(rows, "BASIC.SYSTEM")) {
            opened_directory = true;
            break;
        }
    }
    check(opened_directory, "ProDOS selector opens /HDD/BASIC/ using Down and Return");
    if (opened_directory) {
        test_keyboard_type("\r"); // BASIC.SYSTEM is the first runnable file.
        for (unsigned step = 0; step < 5000000 && cpu_step(cpu, cpld); ++step) {
            if ((step & 0x7F) == 0 && !test_keyboard_pending()) {
                const auto rows = screen_rows();
                if (find_prompt_row(rows) < rows.size()) return true;
            }
        }
    }
    const auto rows = screen_rows();
    for (size_t row = 0; row < rows.size(); ++row) {
        if (rows[row].find_first_not_of(' ') != std::string::npos) {
            std::printf("ProDOS BASIC selection row %02zu [%s]\n", row, rows[row].c_str());
        }
    }
    return false;
}

static void cpu_select_entry(rtl_access_t &cpu, uint16_t entry)
{
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.cpu_real_time = FALSE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.bus_busy = FALSE;
    cpu.is_wait = FALSE;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    cpu.regs.pc = entry;
    test_board_service_cycles = 0;
}

static void set_fixture_driver_context(unsigned slot)
{
    const uint16_t entry = static_cast<uint16_t>(0xC080u + slot * 0x100u);
    ram_write(0x03F0, static_cast<uint8_t>(entry));
    ram_write(0x03F1, static_cast<uint8_t>(entry >> 8));
    ram_write(0x03F2, static_cast<uint8_t>(slot << 4));
    ram_write(0x03F3, static_cast<uint8_t>(slot));
}

static bool cpu_boot_to_sector(rtl_access_t &cpu, cpld_data_t &cpld,
                               unsigned slot, const std::vector<uint8_t> &block0,
                               uint64_t max_steps)
{
    const uint16_t entry = static_cast<uint16_t>(0xC000u + slot * 0x100u);
    cpu_select_entry(cpu, entry);
    bool booted = false;
    for (uint64_t step = 0; step < max_steps; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            booted = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    if (!booted || cpu.regs.x.b != static_cast<uint8_t>(slot << 4) ||
        ram_read(0x0043) != static_cast<uint8_t>(slot << 4)) {
        return false;
    }
    for (unsigned i = 0; i < HDD_BLOCK_SIZE; ++i) {
        if (ram_read(0x0800 + i) != block0[i]) return false;
    }
    return true;
}

static bool run_until_ram_marker(rtl_access_t &cpu, cpld_data_t &cpld,
                                 uint16_t address, uint8_t marker,
                                 uint64_t max_steps)
{
    for (uint64_t step = 0; step < max_steps; ++step) {
        if (ram_read(address) == marker) return true;
        if (!cpu_step(cpu, cpld)) return false;
    }
    return ram_read(address) == marker;
}

static bool run_operator_slot_state_initialization(rtl_access_t &cpu,
                                                   cpld_data_t &cpld,
                                                   unsigned slot)
{
    const uint16_t state_lo = static_cast<uint16_t>(0x0478u + slot);
    const uint16_t state_hi = static_cast<uint16_t>(0x04F8u + slot);
    set_fixture_driver_context(slot);
    ram_write(0x035F, 0);
    cpu_select_entry(cpu, 0x6180);
    const bool initialized = run_until_ram_marker(cpu, cpld, 0x035F, 0xA6, 10000);
    if (!initialized || ram_read(state_lo) != 0 || ram_read(state_hi) != TEST_TRANSPORT_CLEAR_HI) {
        std::printf("Slot %u monitor fixture detail: done=%u PC=$%04X state=%02X/%02X marker=%02X context=%02X/%02X switches=%u/%u/%u/%u/%u\n",
                    slot, initialized ? 1u : 0u, cpu.regs.pc,
                    ram_read(state_lo), ram_read(state_hi), ram_read(0x035F),
                    ram_read(0x03F0), ram_read(0x03F3),
                    cpld.MMU.SW_80STORE, cpld.MMU.SW_RAMRD,
                    cpld.MMU.SW_RAMWR, cpld.MMU.SW_PAGE2,
                    cpld.MMU.SW_ALTZP);
    }
    return initialized && ram_read(state_lo) == 0 &&
           ram_read(state_hi) == TEST_TRANSPORT_CLEAR_HI;
}

static bool check_export(const std::string &path, const uint8_t *slot7,
                         const uint8_t *slot1)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::vector<uint8_t> image(ROM_BACKING_SIZE);
    input.read(reinterpret_cast<char *>(image.data()), image.size());
    if (input.gcount() != static_cast<std::streamsize>(image.size()) || input.peek() != EOF) {
        return false;
    }
    const bool matches = std::memcmp(&image[0x07000], slot7, ROM_SLOT_SIZE) == 0 &&
           std::memcmp(&image[0x01000], slot1, ROM_SLOT_SIZE) == 0 &&
           image[0x07001] == 0x20 && image[0x07003] == 0x00 &&
           image[0x07005] == 0x03 && image[0x070FC] == 0x00 &&
           image[0x070FD] == 0x00 && image[0x070FE] == 0x07 &&
           image[0x070FF] == 0x80 && image[0x07800] != 0 &&
           std::all_of(image.begin() + 0x07100, image.begin() + 0x07800,
                       [](uint8_t byte) { return byte == 0; }) &&
           std::all_of(image.begin() + 0x10000, image.end(),
                       [](uint8_t byte) { return byte == 0; });
    if (!matches) {
        std::printf("Diagnostic export detail: slot1=%02X/%02X slot7=%02X/%02X signature=%02X%02X%02X metadata=%02X%02X%02X%02X expansion=%02X upper=%02X\n",
                    image[0x1000], slot1[0], image[0x7000], slot7[0],
                    image[0x7001], image[0x7003], image[0x7005],
                    image[0x70FC], image[0x70FD], image[0x70FE], image[0x70FF],
                    image[0x7800], image[0x10000]);
    }
    return matches;
}

static bool check_production_export(const std::string &path, const uint8_t *slot7)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::vector<uint8_t> image(ROM_BACKING_SIZE);
    input.read(reinterpret_cast<char *>(image.data()), image.size());
    if (input.gcount() != static_cast<std::streamsize>(image.size()) || input.peek() != EOF) {
        return false;
    }
    const auto zero_slot = [&image](unsigned slot) {
        const size_t offset = slot * ROM_SLOT_SIZE;
        return std::all_of(image.begin() + offset, image.begin() + offset + ROM_SLOT_SIZE,
                           [](uint8_t byte) { return byte == 0; });
    };
    return std::memcmp(&image[0x07000], slot7, ROM_SLOT_SIZE) == 0 &&
           zero_slot(1) && zero_slot(2) && zero_slot(3) && zero_slot(4) &&
           zero_slot(5) && zero_slot(6) &&
           std::all_of(image.begin() + 0x10000, image.end(),
                       [](uint8_t byte) { return byte == 0; });
}

static bool check_single_slot_export(const std::string &path, unsigned slot,
                                     const uint8_t *expected_slot)
{
    std::ifstream input(path, std::ios::binary);
    if (!input || expected_slot == nullptr || slot > 7) return false;
    std::vector<uint8_t> image(ROM_BACKING_SIZE);
    input.read(reinterpret_cast<char *>(image.data()), image.size());
    if (input.gcount() != static_cast<std::streamsize>(image.size()) || input.peek() != EOF) {
        return false;
    }
    for (unsigned image_slot = 0; image_slot < 8; ++image_slot) {
        const size_t offset = image_slot * ROM_SLOT_SIZE;
        if (image_slot == slot) {
            if (std::memcmp(&image[offset], expected_slot, ROM_SLOT_SIZE) != 0) return false;
        } else if (!std::all_of(image.begin() + offset,
                                image.begin() + offset + ROM_SLOT_SIZE,
                                [](uint8_t byte) { return byte == 0; })) {
            return false;
        }
    }
    return std::all_of(image.begin() + 0x10000, image.end(),
                       [](uint8_t byte) { return byte == 0; });
}

static bool run_xa_file_output_tests(const std::string &fixture_root,
                                     const char **slot7_source)
{
    const std::string project_root = fixture_root + "/xa-output-project";
    const std::string image_root = project_root + "/images";
    const std::string output_dir = image_root + "/harddrive";
    const std::string fixture_dir = project_root + "/emulator/onboard/verification/fixtures";
    const std::string multi_source = "emulator/onboard/verification/fixtures/xa_output_multichunk.asm";
    const std::string short_source = "emulator/onboard/verification/fixtures/xa_output_short.asm";
    const std::string failed_chunk = output_dir + "/xa-failed-chunk.bin";
    const std::string failed_final = output_dir + "/xa-failed-final.bin";
    const std::string successful = output_dir + "/xa-successful.bin";
    const std::string handler_failed_chunk = "harddrive/xa-failed-chunk.bin";
    const std::string handler_failed_final = "harddrive/xa-failed-final.bin";
    const std::string handler_successful = "harddrive/xa-successful.bin";
    const std::string source_multi_file = "emulator/onboard/verification/fixtures/xa_output_multichunk.asm";
    const std::string source_short_file = "emulator/onboard/verification/fixtures/xa_output_short.asm";
    const char *multi_sources[] = {multi_source.c_str()};
    const char *short_sources[] = {short_source.c_str()};
    const uint32_t full_size = 1537;
    std::vector<uint8_t> output(full_size);
    bool ok = true;

    ok &= mkdir_if_missing(project_root);
    ok &= mkdir_if_missing(image_root);
    ok &= mkdir_if_missing(output_dir);
    ok &= mkdir_if_missing(project_root + "/emulator");
    ok &= mkdir_if_missing(project_root + "/emulator/onboard");
    ok &= mkdir_if_missing(project_root + "/emulator/onboard/verification");
    ok &= mkdir_if_missing(fixture_dir);
    ok &= copy_file("emulator/onboard/verification/fixtures/xa_output_multichunk.asm",
                    fixture_dir + "/xa_output_multichunk.asm");
    ok &= copy_file("emulator/onboard/verification/fixtures/xa_output_short.asm",
                    fixture_dir + "/xa_output_short.asm");
    if (!ok) return false;

    for (const std::string *path : {&failed_chunk, &failed_final, &successful}) {
        std::ofstream create(*path, std::ios::binary | std::ios::trunc);
        ok &= static_cast<bool>(create);
    }
    ok &= filesys_drv_test_set_root(image_root.c_str()) != FALSE;
    if (!ok) return false;

    filesys_drv_test_limit_next_write(511);
    const int chunk_result = assembler(multi_sources, 1,
                                       const_cast<char *>(handler_failed_chunk.c_str()));
    const bool chunk_ok = chunk_result == Asm_ErrorOutput && file_size(failed_chunk) == 511;
    ok &= chunk_ok;
    std::vector<uint8_t> partial(511);
    const bool chunk_prefix_ok = read_bytes(failed_chunk, 0, partial.data(), partial.size()) &&
        std::all_of(partial.begin(), partial.end(), [](uint8_t byte) { return byte == 0x5A; });
    ok &= chunk_prefix_ok;

    filesys_drv_test_limit_next_write(8);
    const int final_result = assembler(short_sources, 1,
                                       const_cast<char *>(handler_failed_final.c_str()));
    std::vector<uint8_t> short_partial(8);
    const bool final_ok = final_result == Asm_ErrorOutput && file_size(failed_final) == 8 &&
          read_bytes(failed_final, 0, short_partial.data(), short_partial.size()) &&
          std::all_of(short_partial.begin(), short_partial.end(),
                      [](uint8_t byte) { return byte == 0xA6; });
    ok &= final_ok;

    const int success_result = assembler(multi_sources, 1,
                                         const_cast<char *>(handler_successful.c_str()));
    const bool success_ok = success_result == Asm_NoError && file_size(successful) == full_size &&
          read_bytes(successful, 0, output.data(), output.size()) &&
          std::all_of(output.begin(), output.end(), [](uint8_t byte) { return byte == 0x5A; });
    ok &= success_ok;
    uint8_t recovered_image[ROM_SLOT_SIZE] = {};
    const bool recovery_ok = assembler_to_mem(multi_sources, 1, recovered_image,
                                               sizeof(recovered_image)) == Asm_NoError;
    ok &= recovery_ok;

    std::printf("XA file-output evidence: chunk=%d/%llu prefix=%d final=%d/%llu multi=%d/%llu recovery=%d\n",
                chunk_ok ? 1 : 0, (unsigned long long)file_size(failed_chunk),
                chunk_prefix_ok ? 1 : 0,
                final_ok ? 1 : 0, (unsigned long long)file_size(failed_final),
                success_ok ? 1 : 0, (unsigned long long)file_size(successful),
                recovery_ok ? 1 : 0);
    return ok;
}

static bool reset_mailbox_without_transport_recovery(cpld_data_t &cpld)
{
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    // Keep the independent video observer aligned with the physical reset of
    // the Apple switches before the CPU runs the diagnostic boot ROM again.
    mmu_controller_init();
    spi_controller_init();
    keyboard_controller_init();
    return iomem_controller_is_faulted() != FALSE;
}

static bool wait_for_iomem_fault(rtl_access_t &cpu, cpld_data_t &cpld,
                                 uint64_t max_cycles)
{
    for (uint64_t cycle = 0; cycle < max_cycles; ++cycle) {
        if (iomem_controller_is_faulted() != FALSE) return true;
        if (!cpu_step(cpu, cpld)) return false;
    }
    return iomem_controller_is_faulted() != FALSE;
}

static void verify_cpu_transport_recovery(rtl_access_t &cpu, cpld_data_t &cpld,
                                          const uint8_t *fault_image,
                                          unsigned slot, const std::string &cpu_image,
                                          const std::vector<uint8_t> &original_block0)
{
    const uint16_t io_entry = static_cast<uint16_t>(0xC000u + slot * 0x100u);
    const uint16_t screen_hole = static_cast<uint16_t>(0x0478u + slot);
    const uint16_t signature_hole = static_cast<uint16_t>(0x04F8u + slot);
    const unsigned other_slot = slot == 7 ? 4u : 7u;
    const uint16_t other_hole = static_cast<uint16_t>(0x0478u + other_slot);
    const uint32_t aux_hole = 0x10000u + screen_hole;
    const uint32_t aux_signature_hole = 0x10000u + signature_hole;

    // The driver detects the executing IOSEL page even without a preceding
    // boot, then rejects a unit byte claiming a different slot before I/O.
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
    set_fixture_driver_context(slot);
    cpu_init(cpu, cpld, 0x61A0);
    const bool wrong_unit_returned = run_until_ram_marker(cpu, cpld, 0x0362, 0xA8,
                                                          100000);
    check(wrong_unit_returned && ram_read(0x0360) == 0x28 &&
          (ram_read(0x0361) & 1u) != 0 && test_cpu_c0f1_writes == 0 &&
          ram_read(screen_hole) != TEST_TRANSPORT_LOCK &&
          ram_read(signature_hole) != TEST_TRANSPORT_LOCK_HI,
          "independent Cn80 entry rejects a different slot's ProDOS unit before sending an opcode");

    // Mapping regression: seed a lock in MAIN and a different value in AUX,
    // then call the driver from an AUX/PAGE2 caller context. The firmware
    // must reject from MAIN, preserve both sentinels, and restore all switches.
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) {
        ram_write(0x6000u + i, fault_image[i]);
        // The AUX/PAGE2 fixture changes RAMRD while it is running. Keep the
        // same instruction stream in AUX so execution can resume after the
        // production IOSEL trampoline restores the caller's mapping.
        ram_write(0x16000u + i, fault_image[i]);
    }
    set_fixture_driver_context(slot);
    ram_write(screen_hole, 0x00);
    ram_write(signature_hole, TEST_TRANSPORT_LOCK_HI);
    ram_write(aux_hole, 0x00);
    ram_write(aux_signature_hole, TEST_TRANSPORT_CLEAR_HI);
    ram_write(other_hole, 0x3C);
    ram_write(0x0357, 0);
    cpu_init(cpu, cpld, 0x6120);
    const bool aux_mapping_locked = run_until_ram_marker(cpu, cpld, 0x0357, 0xA7, 100000);
    check(aux_mapping_locked && ram_read(0x10350) == 0x27 &&
          (ram_read(0x10351) & 1u) != 0 && test_cpu_c0f1_writes == 0 &&
          ram_read(screen_hole) == 0x00 &&
          ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI &&
          ram_read(aux_hole) == 0x00 &&
          ram_read(aux_signature_hole) == TEST_TRANSPORT_CLEAR_HI &&
          ram_read(other_hole) == 0x3C,
          "AUX/PAGE2 call observes the detected slot's MAIN latch and leaves AUX and other-slot holes untouched");
    if (!aux_mapping_locked || ram_read(0x10350) != 0x27 ||
        (ram_read(0x10351) & 1u) == 0 || test_cpu_c0f1_writes != 0 ||
        ram_read(screen_hole) != 0x00 ||
        ram_read(signature_hole) != TEST_TRANSPORT_LOCK_HI ||
        ram_read(aux_hole) != 0x00 ||
        ram_read(aux_signature_hole) != TEST_TRANSPORT_CLEAR_HI ||
        ram_read(other_hole) != 0x3C) {
        std::printf("Slot %u AUX lock detail: done=%u result=%02X flags=%02X writes=%u main=%02X aux=%02X other=%02X map=%02X/%02X/%02X/%02X\n",
                    slot, aux_mapping_locked ? 1u : 0u, ram_read(0x10350),
                    ram_read(0x10351), test_cpu_c0f1_writes,
                    ram_read(screen_hole), ram_read(aux_hole), ram_read(other_hole),
                    ram_read(0x10352), ram_read(0x10353),
                    ram_read(0x10354), ram_read(0x10355));
    }
    check((ram_read(0x10352) & 0x80) != 0 && (ram_read(0x10353) & 0x80) != 0 &&
          (ram_read(0x10354) & 0x80) != 0 && (ram_read(0x10355) & 0x80) != 0,
          "screen-hole lockout restores caller 80STORE, RAMRD, RAMWRT and PAGE2 states");
    if ((ram_read(0x10352) & 0x80) == 0 || (ram_read(0x10353) & 0x80) == 0 ||
        (ram_read(0x10354) & 0x80) == 0 || (ram_read(0x10355) & 0x80) == 0) {
        std::printf("Slot %u restored mapping detail: %02X/%02X/%02X/%02X\n", slot,
                    ram_read(0x10352), ram_read(0x10353),
                    ram_read(0x10354), ram_read(0x10355));
    }

    test_cpu_c0f1_writes = 0;
    cpu_select_entry(cpu, io_entry);
    bool unknown_ram_booted = false;
    for (uint64_t step = 0; step < 100000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            unknown_ram_booted = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    check(!unknown_ram_booted && !iomem_controller_is_faulted() &&
          test_cpu_c0f1_writes == 0 && ram_read(screen_hole) == 0x00 &&
          ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI,
          "an invalid retained state pair safely locks cold Cn00 without sending IOMEM traffic");

    // Restart the real production transport while retaining CPU RAM, then
    // perform the explicit operator initialization procedure.
    cpu_init(cpu, cpld, io_entry);
    bool cold_restart_stayed_locked = false;
    for (uint64_t step = 0; step < 100000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            cold_restart_stayed_locked = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    check(!cold_restart_stayed_locked && !iomem_controller_is_faulted() &&
          test_cpu_c0f1_writes == 0 && ram_read(screen_hole) == 0x00 &&
          ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI,
          "coordinated reset with retained RAM does not let boot clear a preexisting screen-hole lock");

    ram_write(0x035F, 0);
    cpu_select_entry(cpu, 0x6180);
    const bool monitor_clear_done = run_until_ram_marker(cpu, cpld, 0x035F, 0xA6, 10000);
    check(monitor_clear_done && ram_read(screen_hole) == 0 &&
          ram_read(signature_hole) == TEST_TRANSPORT_CLEAR_HI &&
          ram_read(aux_hole) == 0x00 &&
          ram_read(aux_signature_hole) == TEST_TRANSPORT_CLEAR_HI,
          "verification monitor recovery initializes only the selected MAIN screen holes after coordinated reset");

    // Make AUX state invalid after the operator operation so successful I/O
    // proves that production still uses the canonical MAIN state pair.
    ram_write(aux_hole, TEST_TRANSPORT_LOCK);
    ram_write(aux_signature_hole, 0xC3);

    ram_write(0x0357, 0);
    cpu_select_entry(cpu, 0x6120);
    const bool aux_mapping_status = run_until_ram_marker(cpu, cpld, 0x0357, 0xA7, 100000);
    check(aux_mapping_status && ram_read(0x10350) == 0 &&
          (ram_read(0x10351) & 1u) == 0 && test_cpu_c0f1_writes > 0 &&
          ram_read(screen_hole) == 0 &&
          ram_read(signature_hole) == TEST_TRANSPORT_CLEAR_HI &&
          ram_read(aux_hole) == TEST_TRANSPORT_LOCK &&
          ram_read(aux_signature_hole) == 0xC3 &&
          ram_read(other_hole) == 0x3C &&
          (ram_read(0x10352) & 0x80) != 0 && (ram_read(0x10353) & 0x80) != 0 &&
          (ram_read(0x10354) & 0x80) != 0 && (ram_read(0x10355) & 0x80) != 0,
          "successful status also uses MAIN screen-hole state, preserves AUX/slot isolation, and restores caller mapping");
    if (!aux_mapping_status || ram_read(0x10350) != 0 ||
        (ram_read(0x10351) & 1u) != 0 || test_cpu_c0f1_writes == 0 ||
        ram_read(screen_hole) != 0 ||
        ram_read(signature_hole) != TEST_TRANSPORT_CLEAR_HI ||
        ram_read(aux_hole) != TEST_TRANSPORT_LOCK ||
        ram_read(aux_signature_hole) != 0xC3 ||
        ram_read(other_hole) != 0x3C) {
        std::printf("Slot %u AUX success detail: done=%u result=%02X flags=%02X writes=%u main=%02X aux=%02X other=%02X map=%02X/%02X/%02X/%02X\n",
                    slot, aux_mapping_status ? 1u : 0u, ram_read(0x10350),
                    ram_read(0x10351), test_cpu_c0f1_writes,
                    ram_read(screen_hole), ram_read(aux_hole), ram_read(other_hole),
                    ram_read(0x10352), ram_read(0x10353),
                    ram_read(0x10354), ram_read(0x10355));
    }

    const auto run_fault_case = [&](uint16_t fixture_entry, bool write_fault,
                                    const char *fault_name) {
        memory_controller_init();
        for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
        set_fixture_driver_context(slot);
        ram_write(screen_hole, 0);
        ram_write(signature_hole, TEST_TRANSPORT_CLEAR_HI);
        ram_write(aux_hole, TEST_TRANSPORT_LOCK);
        ram_write(aux_signature_hole, 0xC3);
        ram_write(other_hole, 0x3C);
        cpu_init(cpu, cpld, fixture_entry);
        test_cpu_fault_mode = write_fault ? CPU_FAULT_AFTER_WRITE : CPU_FAULT_AFTER_READ;
        test_cpu_fault_threshold = write_fault ? 8u : 4u;
        const uint16_t result_addr = write_fault ? 0x0320 : 0x0330;
        const uint16_t flags_addr = write_fault ? 0x0321 : 0x0331;
        const uint16_t marker_addr = write_fault ? 0x0322 : 0x0332;
        const uint8_t expected_marker = write_fault ? 0xA5 : 0x5A;
        const bool fault_returned = run_until_ram_marker(cpu, cpld, marker_addr,
                                                         expected_marker,
                                                         2000000);
        const uint64_t wait_cycles = cpu.cpu_cycles - test_cpu_fault_cycle;
        const bool controller_fault = wait_for_iomem_fault(cpu, cpld, 20000);
        check(fault_returned && ram_read(result_addr) == 0x27 &&
              (ram_read(flags_addr) & 1u) != 0 &&
              (write_fault ? test_cpu_c0f1_writes >= 8 : test_cpu_c0f2_reads >= 4) &&
              controller_fault && wait_cycles < 100000 &&
              ram_read(screen_hole) == TEST_TRANSPORT_LOCK &&
              ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI &&
              ram_read(aux_hole) == TEST_TRANSPORT_LOCK &&
              ram_read(aux_signature_hole) == 0xC3 &&
              ram_read(other_hole) == 0x3C,
              fault_name);
        if (!fault_returned || ram_read(result_addr) != 0x27 ||
            (ram_read(flags_addr) & 1u) == 0 || controller_fault == false ||
            wait_cycles >= 100000 || ram_read(screen_hole) != TEST_TRANSPORT_LOCK ||
            ram_read(signature_hole) != TEST_TRANSPORT_LOCK_HI) {
            std::printf("Slot %u %s detail: done=%u result=%02X flags=%02X c0f1=%u c0f2=%u fault=%u wait=%llu state=%02X aux=%02X marker=%02X PC=$%04X X=$%02X Y=$%02X SP=$%04X\n",
                        slot, fault_name, fault_returned ? 1u : 0u,
                        ram_read(result_addr), ram_read(flags_addr),
                        test_cpu_c0f1_writes, test_cpu_c0f2_reads,
                        controller_fault ? 1u : 0u,
                        (unsigned long long)wait_cycles, ram_read(screen_hole),
                        ram_read(aux_hole), ram_read(marker_addr), cpu.regs.pc,
                        cpu.regs.x.b, cpu.regs.y.b, cpu.regs.sp.w);
        }
        if (write_fault) {
            std::vector<uint8_t> block_after_partial(HDD_BLOCK_SIZE);
            check(read_bytes(cpu_image, 0, block_after_partial.data(), block_after_partial.size()) &&
                  block_after_partial == original_block0,
                  "incomplete CPU WRITE never reaches the disposable HDD storage callback");
        }

        // A mailbox reset alone and an ordinary Cn00/PR#n-style entry do not
        // clear the per-slot latch or send a new opcode. The physical RTL
        // reset re-enables the boot overlay; retire it using the same
        // explicitly isolated legacy bank-7 fixture before focused tests.
        const bool mailbox_reset = reset_mailbox_without_transport_recovery(cpld);
        rtl_init_65816(&cpu);
        cpu.cpu_real_time = FALSE;
        cpu.cpu_halt = CPU_HALT_NONE;
        cpu.regs.e = TRUE;
        cpu.regs.p.f_m = TRUE;
        cpu.regs.p.f_x = TRUE;
        cpu.regs.p.f_i = TRUE;
        cpu.regs.sp.w = 0x01FF;
        // The transport fault remains latched in iomem_controller. This
        // verification-only SPI pin stall is reset so the direct ROM can
        // receive its real keyboard event through the normal SPI path.
        test_cpu_fault_mode = CPU_FAULT_NONE;
        test_cpu_fault_active = false;
        const bool mailbox_boot_handoff = test_rom_bank_fixture::release_overlay(cpld);
        test_cpu_c0f1_writes = 0;
        test_cpu_fault_mode = CPU_FAULT_NONE;
        test_cpu_fault_active = false;
        ram_write(0x0326, 0);
        cpu_select_entry(cpu, 0x60A0);
        const bool repeat_returned = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
        const bool repeat_stays_locked = mailbox_reset && mailbox_boot_handoff &&
            repeat_returned && ram_read(0x0323) == 0x27 &&
            (ram_read(0x0324) & 1u) != 0 && test_cpu_c0f1_writes == 0 &&
            ram_read(screen_hole) == TEST_TRANSPORT_LOCK &&
            ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI;
        if (!repeat_stays_locked) {
            std::printf("Slot %u mailbox-reset repeat: reset=%u handoff=%u returned=%u result=%02X flags=%02X writes=%u latch=%02X/%02X marker=%02X PC=$%04X\n",
                        slot, mailbox_reset ? 1u : 0u, mailbox_boot_handoff ? 1u : 0u,
                        repeat_returned ? 1u : 0u, ram_read(0x0323),
                        ram_read(0x0324), test_cpu_c0f1_writes,
                        ram_read(screen_hole), ram_read(signature_hole),
                        ram_read(0x0326), cpu.regs.pc);
        }
        check(repeat_stays_locked,
              "scratch-clobbered second call after mailbox reset stays locked before another opcode");

        test_cpu_c0f1_writes = 0;
        cpu_select_entry(cpu, io_entry);
        bool warm_booted = false;
        for (uint64_t step = 0; step < 100000; ++step) {
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
                warm_booted = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        check(!warm_booted && test_cpu_c0f1_writes == 0 &&
              ram_read(screen_hole) == TEST_TRANSPORT_LOCK &&
              ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI,
              "ordinary warm Cn00/PR#n entry remains blocked while the transport is desynchronized");

        // Production board/transport startup performs the coordinated reset,
        // but retains CPU RAM in this test to prove boot itself cannot erase
        // the latch. Operator clearing is required after that reset.
        cpu_init(cpu, cpld, io_entry);
        bool reset_booted = false;
        for (uint64_t step = 0; step < 100000; ++step) {
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
                reset_booted = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        check(!reset_booted && !iomem_controller_is_faulted() &&
              test_cpu_c0f1_writes == 0 &&
              ram_read(screen_hole) == TEST_TRANSPORT_LOCK &&
              ram_read(signature_hole) == TEST_TRANSPORT_LOCK_HI,
              "coordinated transport restart alone retains the fail-closed latch with retained RAM");

        set_fixture_driver_context(slot);
        ram_write(0x035F, 0);
        cpu_select_entry(cpu, 0x6180);
        const bool recovered_by_operator = run_until_ram_marker(cpu, cpld, 0x035F, 0xA6, 10000);
        ram_write(0x0326, 0);
        test_cpu_c0f1_writes = 0;
        cpu_select_entry(cpu, 0x60A0);
        const bool status_after_recovery = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
        check(recovered_by_operator && ram_read(screen_hole) == 0 &&
              ram_read(signature_hole) == TEST_TRANSPORT_CLEAR_HI &&
              ram_read(aux_hole) == TEST_TRANSPORT_LOCK &&
              ram_read(aux_signature_hole) == 0xC3 && status_after_recovery &&
              ram_read(0x0323) == 0 && (ram_read(0x0324) & 1u) == 0 &&
              test_cpu_c0f1_writes > 0,
              "monitor clear after coordinated restart restores STATUS and permits recovery without protocol changes");
        const bool recovered_boot = cpu_boot_to_sector(cpu, cpld, slot, original_block0, 1000000);
        check(recovered_boot,
              "post-recovery boot reads all of block 0 and transfers with the detected ProDOS unit in X");
        std::printf("Slot %u transport %s wait cycles: %llu (firmware bound < 100000)\n",
                    slot, fault_name, (unsigned long long)wait_cycles);
    };

    run_fault_case(0x6000, true,
                   "CPU partial WRITE times out below the IOMEM deadline and latches slot-owned state");
    run_fault_case(0x6060, false,
                   "CPU stalled READ returns below the IOMEM deadline and latches uncertain framing");
}

static void verify_cpu_driver_diagnostic(rtl_access_t &cpu, cpld_data_t &cpld,
                                         const uint8_t *diagnostic_image,
                                         const uint8_t *fault_image,
                                         unsigned slot, const std::string &cpu_image,
                                         const char *original_image,
                                         const std::vector<uint8_t> &original_block0)
{
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) {
        ram_write(0x6000u + i, fault_image[i]);
    }
    set_fixture_driver_context(slot);
    cpu_init(cpu, cpld, 0x6180);
    const bool state_initialized = run_operator_slot_state_initialization(cpu, cpld, slot);
    check(state_initialized,
          "verification monitor initializes valid slot-owned state before the driver regression");
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) {
        ram_write(0x6000u + i, diagnostic_image[i]);
    }
    set_fixture_driver_context(slot);
    cpu_select_entry(cpu, 0x6000);
    const bool diagnostic_done = run_until_ram_marker(cpu, cpld, 0x0313, 0xA5,
                                                      30000000);
    if (!diagnostic_done) {
        std::printf("Slot %u CPU diagnostic stopped at PC=$%04X exec_state=%d halt=%d marker=$%02X command=$%02X unit=$%02X\n",
                    slot, cpu.regs.pc, cpu.exec_state, cpu.cpu_halt,
                    ram_read(0x0313), ram_read(0x0042), ram_read(0x0043));
    }
    check(diagnostic_done,
          "relocated CPU diagnostic completes STATUS, READ, controlled WRITE and error calls");
    check(ram_read(0x0300) == 0 && ram_read(0x0301) == 0x00 &&
          ram_read(0x0302) == 0x40 && (ram_read(0x0303) & 1) == 0,
          "ProDOS STATUS returns 0x4000 blocks, A=0 and carry clear for the detected slot");
    check(ram_read(0x0304) == 0 && (ram_read(0x0305) & 1) == 0,
          "ProDOS READ returns success through the relocated CPU driver entry");
    check(ram_read(0x0306) == 0 && (ram_read(0x0307) & 1) == 0,
          "ProDOS WRITE waits for completed storage and returns success through the relocated entry");
    check(ram_read(0x0308) == 0 && (ram_read(0x0309) & 1) == 0,
          "READ after WRITE returns success through the same mailbox path");
    check(ram_read(0x030A) == 0x27 && (ram_read(0x030B) & 1) != 0,
          "out-of-range block maps to ProDOS I/O error with carry set");
    check(ram_read(0x030C) == 0 && (ram_read(0x030D) & 1) == 0,
          "fully consumed out-of-range error leaves the next STATUS request synchronized");
    check(ram_read(0x030E) == 0x28 && (ram_read(0x030F) & 1) != 0,
          "absent second drive maps to No Device with carry set");
    check(ram_read(0x0310) == 0x27 && (ram_read(0x0311) & 1) != 0,
          "unsupported FORMAT returns a ProDOS I/O error");
    check(ram_read(0x0314) == 0x5A && ram_read(0x0315) == 0xA5 &&
          ram_read(0x0316) == 0x69 && ram_read(0x0317) == 0x96,
          "READ and WRITE preserve caller X/Y registers for the detected slot");
    check(ram_read(0x0318) == ram_read(0x0319),
          "READ balances stack use across the CFFF trampoline and private scratch frame");

    bool diagnostic_read_matches = true;
    bool write_readback_matches = true;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE; ++i) {
        diagnostic_read_matches = diagnostic_read_matches &&
                                  ram_read(0x1201 + i) == original_block0[i];
        const uint8_t expected = i < 256 ? 0xA5 : 0x5A;
        write_readback_matches = write_readback_matches &&
                                 ram_read(0x1807 + i) == expected;
    }
    check(diagnostic_read_matches,
          "nonaligned ProDOS buffer receives all 512 block-0 bytes across page boundaries");
    check(write_readback_matches,
          "nonaligned 512-byte write/readback preserves both byte patterns");

    std::vector<uint8_t> expected_written(HDD_BLOCK_SIZE);
    std::fill(expected_written.begin(), expected_written.begin() + 256, 0xA5);
    std::fill(expected_written.begin() + 256, expected_written.end(), 0x5A);
    std::vector<uint8_t> actual_written(HDD_BLOCK_SIZE);
    const uint32_t last_block_offset = 0x3FFFu * HDD_BLOCK_SIZE;
    check(read_bytes(cpu_image, last_block_offset, actual_written.data(), actual_written.size()) &&
          actual_written == expected_written,
          "controlled WRITE changed only the selected last block on the disposable image");
    std::vector<uint8_t> original_adjacent(HDD_BLOCK_SIZE);
    std::vector<uint8_t> actual_adjacent(HDD_BLOCK_SIZE);
    check(read_bytes(original_image, 0x3FFEu * HDD_BLOCK_SIZE,
                     original_adjacent.data(), original_adjacent.size()) &&
          read_bytes(cpu_image, 0x3FFEu * HDD_BLOCK_SIZE,
                     actual_adjacent.data(), actual_adjacent.size()) &&
          actual_adjacent == original_adjacent,
          "controlled write leaves the adjacent block unchanged");
}

int run_slot7_firmware_tests(const char *fixture_root, const char *original_image)
{
    checks = 0;
    failures = 0;
    if (fixture_root == nullptr || original_image == nullptr) return 1;

    filesys_drv_init();
    uint8_t slot7_image[ROM_SLOT_SIZE] = {};
    uint8_t repeated_image[ROM_SLOT_SIZE];
    uint8_t diagnostic_image[ROM_SLOT_SIZE] = {};
    uint8_t export_fixture_image[ROM_SLOT_SIZE] = {};
    uint8_t readonly_image[ROM_SLOT_SIZE] = {};
    uint8_t error_image[ROM_SLOT_SIZE];
    int syntax_result;
    const char *slot7_files[] = {"firmware/harddrive/slot7_hdd.asm"};
    const char *diagnostic_files[] = {"emulator/onboard/verification/fixtures/slot7_cpu_diagnostic.asm"};
    const char *export_fixture_files[] = {"emulator/onboard/verification/fixtures/slot1_rom_export.asm"};
    const char *readonly_files[] = {"emulator/onboard/verification/fixtures/slot7_cpu_readonly_diagnostic.asm"};
    const char *fault_files[] = {"emulator/onboard/verification/fixtures/slot7_cpu_fault_diagnostic.asm"};
    const char *bad_files[] = {"emulator/onboard/verification/fixtures/xa_bad_syntax.asm"};
    const char *overflow_files[] = {"emulator/onboard/verification/fixtures/xa_overflow.asm"};
    const char *missing_files[] = {"firmware/harddrive/verification/missing.asm"};

    check(assembler_to_mem(slot7_files, 1, slot7_image, sizeof(slot7_image)) == Asm_NoError,
          "embedded XA assembles the maintained slot-7 firmware");
    check(assembler_to_mem(slot7_files, 1, repeated_image, sizeof(repeated_image)) == Asm_NoError &&
          std::memcmp(slot7_image, repeated_image, sizeof(slot7_image)) == 0,
          "successive XA builds reset their output index and remain deterministic");
    std::ifstream firmware_source_file(slot7_files[0]);
    const std::string firmware_source(
        (std::istreambuf_iterator<char>(firmware_source_file)), std::istreambuf_iterator<char>());
    const uint8_t slot_detection_sequence[] = {0x20, 0x58, 0xFF, 0xBA, 0xBD, 0x00, 0x01};
    size_t slot_detection_count = 0;
    const uint8_t *image_cursor = slot7_image;
    const uint8_t *image_end = slot7_image + sizeof(slot7_image);
    while (image_cursor < image_end) {
        const uint8_t *match = std::search(image_cursor, image_end,
                                          std::begin(slot_detection_sequence),
                                          std::end(slot_detection_sequence));
        if (match == image_end) break;
        ++slot_detection_count;
        image_cursor = match + 1;
    }
    check(firmware_source_file.is_open() && slot_detection_count == 2 &&
          firmware_source.find("$0700") == std::string::npos &&
          firmware_source.find("$C700") == std::string::npos &&
          firmware_source.find("$C780") == std::string::npos &&
          firmware_source.find("LDA #$70") == std::string::npos &&
          firmware_source.find("CMP #$70") == std::string::npos &&
          firmware_source.find("$047F") == std::string::npos &&
          firmware_source.find("$04FF") == std::string::npos &&
          firmware_source.find("SCREEN_HOLE_STATE_LO") != std::string::npos &&
          firmware_source.find("SCREEN_HOLE_STATE_HI") != std::string::npos &&
          firmware_source.find("LDA ($3D),Y") != std::string::npos,
          "both executable IOSEL entries use FF58/stack slot detection and have no fixed-slot references");
    check(slot7_image[0] == 0xA2 && slot7_image[1] == 0x20 &&
          slot7_image[3] == 0x00 && slot7_image[5] == 0x03,
          "slot-independent boot signature occupies IOSEL offsets 01/03/05");
    check(slot7_image[6] == 0xA9 && slot7_image[7] == 0x3C,
          "Apple autostart cold scan sees the required Cn07=$3C boot signature");
    check(slot7_image[0xFC] == 0 && slot7_image[0xFD] == 0 &&
          slot7_image[0xFE] == 0x07 && slot7_image[0xFF] == 0x80,
          "dynamic block count, STATUS/READ/WRITE flags and driver entry metadata are emitted");
    check(std::all_of(slot7_image + 0x100, slot7_image + 0x800,
                      [](uint8_t byte) { return byte == 0; }),
          "XA origin gap from IOSEL metadata to C800 expansion is zero-filled");

    std::memset(error_image, 0xA5, sizeof(error_image));
    syntax_result = assembler_to_mem(bad_files, 1, error_image, sizeof(error_image));
    check(syntax_result != Asm_NoError &&
          std::all_of(error_image, error_image + sizeof(error_image),
                      [](uint8_t byte) { return byte == 0; }),
          "XA invalid addressing mode fails closed and clears partial output");
    std::memset(error_image, 0xA5, sizeof(error_image));
    check(assembler_to_mem(overflow_files, 1, error_image, sizeof(error_image)) == Asm_ErrorOutput &&
          std::all_of(error_image, error_image + sizeof(error_image),
                      [](uint8_t byte) { return byte == 0; }),
          "XA output beyond the 4 KiB slot limit is rejected without stale bytes");
    check(assembler_to_mem(missing_files, 1, error_image, sizeof(error_image)) != Asm_NoError,
          "missing XA source fails closed");
    std::memset(error_image, 0xA5, sizeof(error_image));
    check(assembler_to_mem(nullptr, 0, error_image, sizeof(error_image)) == Asm_ErrorInvalidInput &&
          std::all_of(error_image, error_image + sizeof(error_image),
                      [](uint8_t byte) { return byte == 0; }),
          "invalid XA arguments clear the destination and fail closed");
    check(assembler_to_mem(diagnostic_files, 1, diagnostic_image,
                           sizeof(diagnostic_image)) == Asm_NoError,
          "XA state is reusable after syntax, overflow and missing-source failures");
    check(assembler_to_mem(export_fixture_files, 1, export_fixture_image,
                           sizeof(export_fixture_image)) == Asm_NoError,
          "embedded XA assembles a minimal independent slot-1 export fixture");
    check(assembler_to_mem(readonly_files, 1, readonly_image,
                           sizeof(readonly_image)) == Asm_NoError,
          "embedded XA assembles the separate slot-1 write-protect probe");
    uint8_t fault_image[ROM_SLOT_SIZE] = {};
    check(assembler_to_mem(fault_files, 1, fault_image, sizeof(fault_image)) == Asm_NoError,
          "embedded XA assembles the separate transport-fault CPU fixture");
    check(run_xa_file_output_tests(fixture_root, slot7_files),
          "XA file output reports chunk/final short writes, stops emission, and recovers for a later assembly");
    check(filesys_drv_test_set_root("images") != FALSE,
          "restore the repository project root after disposable XA file-output tests");

    const std::string cpu_root = std::string(fixture_root) + "/slot7-cpu";
    const std::string cpu_hdd_dir = cpu_root + "/harddrive";
    const std::string cpu_image = cpu_hdd_dir + "/hdd_01.bin";
    const std::string export_image = cpu_root + "/slot7-image-export.bin";
    check(mkdir_if_missing(cpu_root) && mkdir_if_missing(cpu_hdd_dir),
          "create a separate disposable disk-image directory for CPU tests");
    check(copy_file(original_image, cpu_image),
          "copy the protected original HDD image before CPU boot/write verification");

    std::vector<uint8_t> original_block0(HDD_BLOCK_SIZE);
    check(read_bytes(original_image, 0, original_block0.data(), original_block0.size()),
          "read block 0 from the protected source image for later comparison");

    uint8_t *slot7_rom = rom_backing_slot_buffer(7);
    uint8_t *slot4_rom = rom_backing_slot_buffer(4);
    uint8_t *slot1_rom = rom_backing_slot_buffer(1);
    check(slot7_rom != nullptr && slot4_rom != nullptr && slot1_rom != nullptr,
          "runtime ROM buffers exist for the default slot, alternate slot and verification client");
    if (slot7_rom == nullptr || slot4_rom == nullptr || slot1_rom == nullptr) {
        return static_cast<int>(failures + 1);
    }

    const unsigned unrelated_slots[] = {1, 2, 4, 5, 6};
    for (unsigned slot : unrelated_slots) {
        std::memset(rom_backing_slot_buffer(slot), 0, ROM_SLOT_SIZE);
    }

    check(rom_firmware_init() != FALSE &&
          std::memcmp(slot7_rom, slot7_image, sizeof(slot7_image)) == 0,
          "production ROM firmware loader assembles and publishes the expected slot-7 image");
    std::vector<uint8_t> slot1_before(ROM_SLOT_SIZE);
    std::vector<uint8_t> slot2_before(ROM_SLOT_SIZE);
    std::vector<uint8_t> slot4_before(ROM_SLOT_SIZE);
    std::vector<uint8_t> slot5_before(ROM_SLOT_SIZE);
    std::vector<uint8_t> slot6_before(ROM_SLOT_SIZE);
    std::memcpy(slot1_before.data(), rom_backing_slot_buffer(1), ROM_SLOT_SIZE);
    std::memcpy(slot2_before.data(), rom_backing_slot_buffer(2), ROM_SLOT_SIZE);
    std::memcpy(slot4_before.data(), rom_backing_slot_buffer(4), ROM_SLOT_SIZE);
    std::memcpy(slot5_before.data(), rom_backing_slot_buffer(5), ROM_SLOT_SIZE);
    std::memcpy(slot6_before.data(), rom_backing_slot_buffer(6), ROM_SLOT_SIZE);

    const std::string missing_firmware_root = std::string(fixture_root) + "/missing-firmware/images";
    check(mkdir_if_missing(std::string(fixture_root) + "/missing-firmware") &&
          mkdir_if_missing(missing_firmware_root) &&
          filesys_drv_test_set_root(missing_firmware_root.c_str()) != FALSE,
          "select an isolated project root without production firmware for loader failure verification");
    const bool loader_failed_closed = rom_firmware_init() == FALSE &&
        rom_backing_data() == nullptr &&
        std::all_of(slot7_rom, slot7_rom + ROM_SLOT_SIZE, [](uint8_t byte) { return byte == 0; }) &&
        std::memcmp(slot1_before.data(), rom_backing_slot_buffer(1), ROM_SLOT_SIZE) == 0 &&
        std::memcmp(slot2_before.data(), rom_backing_slot_buffer(2), ROM_SLOT_SIZE) == 0 &&
        std::memcmp(slot4_before.data(), rom_backing_slot_buffer(4), ROM_SLOT_SIZE) == 0 &&
        std::memcmp(slot5_before.data(), rom_backing_slot_buffer(5), ROM_SLOT_SIZE) == 0 &&
        std::memcmp(slot6_before.data(), rom_backing_slot_buffer(6), ROM_SLOT_SIZE) == 0;
    check(loader_failed_closed,
          "production loader clears stale slot-7 firmware on source failure and preserves every unrelated slot");
    check(filesys_drv_test_set_root("images") != FALSE && rom_firmware_init() != FALSE &&
          std::memcmp(slot7_rom, slot7_image, sizeof(slot7_image)) == 0,
          "production ROM loader recovers on the next successful initialization");

    check(filesys_drv_test_set_root(cpu_root.c_str()) != FALSE,
          "select only the disposable CPU-test media root");
    memory_controller_init();
    rom_backing_init();
    check(rom_backing_write_image(export_image.c_str()) == 0 &&
          check_production_export(export_image, slot7_image),
          "normal 128 KiB export contains only the intended production ROM and leaves other slots reserved");
    std::memcpy(slot1_rom, export_fixture_image, sizeof(export_fixture_image));
    memory_controller_init();
    rom_backing_init();
    check(rom_backing_write_image(export_image.c_str()) == 0 &&
          check_export(export_image, slot7_image, export_fixture_image),
          "separate verification export adds only the dedicated slot-1 fixture to production ROM");

    cpld_data_t cpld{};
    rtl_access_t cpu{};

    std::memset(slot1_rom, 0, ROM_SLOT_SIZE);
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
    const bool fresh_slot7_state = ram_read(0x047F) == 0xA0 &&
                                   ram_read(0x04FF) == 0xA0;
    cpu_init_reset(cpu, cpld);
    bool entered_slot7_from_autostart = false;
    bool booted_to_sector = false;
    const uint64_t boot_step_limit = 50000000;
    for (uint64_t step = 0; step < boot_step_limit; ++step) {
        if (cpu.regs.pc == 0xC700 && cpu.exec_state == Exec_State_Fetch) {
            entered_slot7_from_autostart = true;
        }
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch &&
            cpu.cpu_cycles != 0) {
            booted_to_sector = true;
            break;
        }
        if (!entered_slot7_from_autostart && cpu.regs.pc == 0xE000 &&
            cpu.exec_state == Exec_State_Fetch) break;
        if (!cpu_step(cpu, cpld)) break;
    }
    check(fresh_slot7_state && entered_slot7_from_autostart && booted_to_sector &&
          cpu.regs.x.b == 0x70 && ram_read(0x0043) == 0x70,
          "fresh Apple reset/autostart boots slot 7 without monitor initialization and returns X/unit $70");
    check(ram_read(0x047F) == 0 && ram_read(0x04FF) == TEST_TRANSPORT_CLEAR_HI,
          "cold slot-7 autostart initializes its MAIN screen-hole state before the first HDD request");
    bool boot_sector_matches = booted_to_sector;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && boot_sector_matches; ++i) {
        boot_sector_matches = ram_read(0x0800 + i) == original_block0[i];
    }
    check(boot_sector_matches,
          "all 512 block-0 bytes reached RAM through CPU, mailbox, SPI and consolidated RTL");
    check(ram_read(0x03F2) == 0x03 && ram_read(0x03F3) == 0xE0 &&
          ram_read(0x03F4) == 0x45,
          "cold autostart consumes its one-shot marker with Apple's standard E003 warm vector");

    // The ProDOS block-0 loader performs real driver calls for the system file.
    // It receives the Apple disk-boot register convention established at C700.
    bool prodos_load_entry = false;
    const uint64_t prodos_load_step_limit = 50000000;
    for (uint64_t step = 0; step < prodos_load_step_limit; ++step) {
        if (cpu.regs.pc == 0x2000 && cpu.exec_state == Exec_State_Fetch) {
            prodos_load_entry = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    check(prodos_load_entry,
          "raw ProDOS boot block completes its directory reads and transfers to the system load address $2000");
    std::vector<uint8_t> expected_prodos_first_block(HDD_BLOCK_SIZE);
    bool prodos_first_block_matches =
        read_bytes(original_image, 11u * HDD_BLOCK_SIZE,
                   expected_prodos_first_block.data(), expected_prodos_first_block.size());
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && prodos_first_block_matches; ++i) {
        prodos_first_block_matches = ram_read(0x2000 + i) == expected_prodos_first_block[i];
    }
    check(prodos_first_block_matches,
          "ProDOS directory lookup reads the PRODOS system file's first block into $2000");

    verify_cpu_driver_diagnostic(cpu, cpld, diagnostic_image, fault_image, 7, cpu_image,
                                 original_image, original_block0);
    verify_cpu_transport_recovery(cpu, cpld, fault_image, 7,
                                  cpu_image, original_block0);

    // Test runtime write protection after the successful writable-media pass.
    const bool made_read_only = chmod(cpu_image.c_str(), 0444) == 0;
    check(made_read_only, "make only the disposable CPU-test image read-only");
    if (made_read_only) {
        std::memcpy(slot1_rom, readonly_image, sizeof(readonly_image));
        memory_controller_init();
        for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
        set_fixture_driver_context(7);
        cpu_init(cpu, cpld, 0x6180);
        check(run_operator_slot_state_initialization(cpu, cpld, 7),
              "operator initialization establishes slot-7 state before write-protect verification");
        cpu_select_entry(cpu, 0xC100);
        const bool readonly_done = run_until_ram_marker(cpu, cpld, 0x0314, 0x5A, 30000000);
        if (!readonly_done) {
            std::printf("Read-only diagnostic stopped at PC=$%04X exec_state=%d marker=$%02X result=$%02X flags=$%02X\n",
                        cpu.regs.pc, cpu.exec_state, ram_read(0x0314),
                        ram_read(0x0312), ram_read(0x0313));
        }
        check(readonly_done,
              "CPU read-only WRITE diagnostic returns without retrying");
        check(ram_read(0x0312) == 0x2B && (ram_read(0x0313) & 1) != 0,
              "HDD write-protect status maps to ProDOS $2B with carry set");
        check(chmod(cpu_image.c_str(), 0644) == 0,
              "restore write permission on the disposable image");
    }

    const std::string missing_root = std::string(fixture_root) + "/slot7-missing-media";
    const std::string missing_hdd_dir = missing_root + "/harddrive";
    const bool missing_root_ready = mkdir_if_missing(missing_root) &&
                                    mkdir_if_missing(missing_hdd_dir) &&
                                    filesys_drv_test_set_root(missing_root.c_str()) != FALSE;
    check(missing_root_ready, "select a disposable empty media root for boot-error verification");
    if (missing_root_ready) {
        memory_controller_init();
        for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
        set_fixture_driver_context(7);
        cpu_init(cpu, cpld, 0x6180);
        check(run_operator_slot_state_initialization(cpu, cpld, 7),
              "operator initialization establishes slot-7 state before missing-media boot verification");
        cpu_select_entry(cpu, 0xC700);
        bool booted_without_media = false;
        for (uint64_t step = 0; step < 100000; ++step) {
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
                booted_without_media = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        const uint8_t boot_trampoline[] = {0x9C, 0x46, 0xC0, 0x6C, 0xFC, 0xFF};
        bool trampoline_intact = true;
        for (unsigned i = 0; i < sizeof(boot_trampoline); ++i) {
            trampoline_intact &= ram_read(0x0800u + i) == boot_trampoline[i];
        }
        check(!booted_without_media && trampoline_intact,
              "missing-media boot fails closed after the real reset handoff trampoline");
        check(filesys_drv_test_set_root(cpu_root.c_str()) != FALSE,
              "restore the disposable writable media root after boot-error verification");
    }

    // Relocate the exact production-loaded 4 KiB image to slot 4 through the
    // existing ROM buffer interface. Slot 7 is empty during alternate-slot
    // execution; no alternate assembly or image patch is performed.
    const std::string slot4_export_image = cpu_root + "/slot4-image-export.bin";
    std::memcpy(slot4_rom, slot7_image, ROM_SLOT_SIZE);
    std::memset(slot7_rom, 0, ROM_SLOT_SIZE);
    rom_backing_init();
    check(std::memcmp(slot4_rom, slot7_image, ROM_SLOT_SIZE) == 0 &&
          std::all_of(slot7_rom, slot7_rom + ROM_SLOT_SIZE,
                      [](uint8_t byte) { return byte == 0; }),
          "slot 4 receives the identical assembled ROM while slot 7 is removed");
    std::memset(slot1_rom, 0, ROM_SLOT_SIZE);
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
    const bool fresh_slot4_state = ram_read(0x047C) == 0xA0 &&
                                   ram_read(0x04FC) == 0xA0;
    cpu_init_reset(cpu, cpld);
    bool entered_slot4_from_autostart = false;
    bool booted_slot4_to_sector = false;
    for (uint64_t step = 0; step < 50000000; ++step) {
        if (cpu.regs.pc == 0xC400 && cpu.exec_state == Exec_State_Fetch) {
            entered_slot4_from_autostart = true;
        }
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch &&
            cpu.cpu_cycles != 0) {
            booted_slot4_to_sector = true;
            break;
        }
        if (!entered_slot4_from_autostart && cpu.regs.pc == 0xE000 &&
            cpu.exec_state == Exec_State_Fetch) break;
        if (!cpu_step(cpu, cpld)) break;
    }
    bool slot4_block_matches = booted_slot4_to_sector &&
                               cpu.regs.x.b == 0x40 && ram_read(0x0043) == 0x40;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && slot4_block_matches; ++i) {
        slot4_block_matches = ram_read(0x0800 + i) == original_block0[i];
    }
    check(fresh_slot4_state && entered_slot4_from_autostart && slot4_block_matches,
          "identical slot-4 ROM cold-boots through Apple autostart without monitor initialization, X/unit $40");
    check(ram_read(0x047C) == 0 && ram_read(0x04FC) == TEST_TRANSPORT_CLEAR_HI &&
          ram_read(0x047F) == 0xA0 && ram_read(0x04FF) == 0xA0,
          "slot-4 cold initialization touches only its detected MAIN screen holes");
    verify_cpu_driver_diagnostic(cpu, cpld, diagnostic_image, fault_image, 4, cpu_image,
                                 original_image, original_block0);
    verify_cpu_transport_recovery(cpu, cpld, fault_image, 4,
                                  cpu_image, original_block0);

    std::memset(slot1_rom, 0, ROM_SLOT_SIZE);
    rom_backing_init();
    check(rom_backing_write_image(slot4_export_image.c_str()) == 0 &&
          check_single_slot_export(slot4_export_image, 4, slot7_image),
          "normal 128 KiB export maps the identical ROM only to the temporary slot-4 placement");
    std::memcpy(slot7_rom, slot7_image, ROM_SLOT_SIZE);
    std::memset(slot4_rom, 0, ROM_SLOT_SIZE);
    rom_backing_init();
    check(rom_backing_write_image(export_image.c_str()) == 0 &&
          check_production_export(export_image, slot7_image),
          "production ROM export remains configured for slot 7 after relocation verification");

    // The diagnostic client occupies slot 1 while the driver tests run. Remove
    // it before a real ProDOS boot so expansion-ROM probing sees an empty slot.
    std::memset(slot1_rom, 0, ROM_SLOT_SIZE);
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) ram_write(0x6000u + i, fault_image[i]);
    cpu_init_reset(cpu, cpld);
    bool entered_slot7_from_cold_reset = false;
    bool boot_sector_started = false;
    for (uint64_t step = 0; step < 50000000; ++step) {
        if (cpu.regs.pc == 0xC700 && cpu.exec_state == Exec_State_Fetch) {
            entered_slot7_from_cold_reset = true;
        }
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            boot_sector_started = true;
            break;
        }
        if (!entered_slot7_from_cold_reset && cpu.regs.pc == 0xE000 &&
            cpu.exec_state == Exec_State_Fetch) break;
        if (!cpu_step(cpu, cpld)) break;
    }
    check(entered_slot7_from_cold_reset && boot_sector_started &&
          ram_read(0x047F) == 0 && ram_read(0x04FF) == TEST_TRANSPORT_CLEAR_HI,
          "fresh slot-7 power-on boot and ProDOS load require no Apple Monitor intervention");
    bool prodos_prefix_prompt = false;
    bool prodos_prompt = false;
    bool catalog_readback = false;
    bool cold_start_selector_ready = false;
    if (boot_sector_started) {
        for (uint64_t step = 0; step < 50000000; ++step) {
            if (cpu.regs.pc == 0x2000 && cpu.exec_state == Exec_State_Fetch) {
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        for (uint64_t step = 0; step < 50000000; ++step) {
            if ((step & 0x0FFFu) == 0) {
                const std::vector<std::string> current = screen_rows();
                prodos_prefix_prompt = rows_contain_text(current, "ENTER PREFIX");
                prodos_prompt = find_prompt_row(current) < current.size();
                cold_start_selector_ready =
                    rows_contain_text(current, "APPLEWORKS") &&
                    rows_contain_text(current, "RETURN: Select");
                if (prodos_prefix_prompt || prodos_prompt || cold_start_selector_ready) {
                    break;
                }
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        if (cold_start_selector_ready) {
            prodos_prompt = open_basic_from_prodos_selector(cpu, cpld);
            check(prodos_prompt, "BASIC.SYSTEM launched from the supplied ProDOS selector");
        }
        if (prodos_prefix_prompt && !prodos_prompt) {
            // This source image keeps BASIC.SYSTEM under /BASIC. Select that
            // prefix through the Apple keyboard data/strobe registers.
            test_keyboard_type("\rBASIC/BASIC.SYSTEM\r");
            uint32_t wait_for_command_prompt = 0;
            for (uint64_t step = 0; step < 5000000; ++step) {
                if ((step & 0x003Fu) == 0 && screen_contains_prompt() &&
                !test_keyboard_pending() && cpu.regs.pc >= 0xC200 &&
                cpu.regs.pc < 0xC300) {
                    prodos_prompt = true;
                    break;
                }
                if (!cpu_step(cpu, cpld)) break;
                if (cpu.regs.pc >= 0xC200 && cpu.regs.pc < 0xC300) {
                    if (++wait_for_command_prompt >= 1024) break;
                } else {
                    wait_for_command_prompt = 0;
                }
            }
        }
        if (prodos_prompt) {
            const std::vector<std::string> screen_before_catalog = screen_rows();
            test_keyboard_type("CATALOG /HDD/BASIC\r");
            bool command_echo = false;
            bool fresh_directory_entry = false;
            bool fresh_prompt_after_directory = false;
            for (uint64_t step = 0; step < 5000000; ++step) {
                if (!cpu_step(cpu, cpld)) break;
                if ((step & 0x007Fu) == 0) {
                    const std::vector<std::string> current = screen_rows();
                    size_t command_row = current.size();
                    size_t directory_row = current.size();
                    command_echo = rows_contain_text(current, "CATALOG /HDD/BASIC");
                    for (size_t row = 0; row < current.size(); ++row) {
                        if (current[row].find("CATALOG /HDD/BASIC") != std::string::npos) {
                            command_row = row;
                        }
                    }
                    if (command_row < current.size()) {
                        for (size_t row = command_row + 1; row < current.size(); ++row) {
                            if (current[row].find("BASIC.SYSTEM") != std::string::npos &&
                                current[row] != screen_before_catalog[row]) {
                                directory_row = row;
                                fresh_directory_entry = true;
                                break;
                            }
                        }
                    }
                    if (directory_row < current.size()) {
                        const size_t prompt_row = find_prompt_row(current);
                        fresh_prompt_after_directory = prompt_row > directory_row &&
                            prompt_row < current.size() && !test_keyboard_pending();
                    }
                    if (fresh_directory_entry &&
                        fresh_prompt_after_directory &&
                        !test_keyboard_pending() && cpu.regs.pc >= 0xC200 &&
                        cpu.regs.pc < 0xC300) {
                        catalog_readback = true;
                        break;
                    }
                }
            }
        const std::vector<std::string> final_catalog_screen = screen_rows();
        size_t final_directory_row = final_catalog_screen.size();
        for (size_t row = 0; row < final_catalog_screen.size(); ++row) {
            if (final_catalog_screen[row].find("BASIC.SYSTEM") != std::string::npos &&
                final_catalog_screen[row] != screen_before_catalog[row]) {
                final_directory_row = row;
                break;
            }
        }
        const size_t final_prompt_row = find_prompt_row(final_catalog_screen);
        fresh_directory_entry = final_directory_row < final_catalog_screen.size();
        fresh_prompt_after_directory = fresh_directory_entry &&
            final_prompt_row > final_directory_row && final_prompt_row < final_catalog_screen.size() &&
            !test_keyboard_pending();
            fresh_prompt_after_directory = fresh_directory_entry &&
                fresh_prompt_after_directory && cpu.regs.pc >= 0xC200 &&
                cpu.regs.pc < 0xC300 &&
                test_input_driver_read_count() == std::strlen("CATALOG /HDD/BASIC\r");
            catalog_readback = fresh_prompt_after_directory;
            check(test_input_driver_read_count() == std::strlen("CATALOG /HDD/BASIC\r") &&
                  !test_keyboard_pending(),
                  "all CATALOG command keys arrived through the production keyboard input boundary");
            check(fresh_directory_entry,
                  "CATALOG produced a changed post-command BASIC.SYSTEM directory row");
            check(fresh_prompt_after_directory,
                  "the ProDOS prompt execution loop resumed after the fresh directory result");
            if (catalog_readback) {
                std::printf("Integrated CATALOG /HDD/BASIC read %zu keys, listed [%s], and returned to the prompt\n",
                            test_input_driver_read_count(),
                            final_catalog_screen[final_directory_row].c_str());
            } else {
                std::printf("CATALOG screen detail: echo=%u entry=%u prompt=%u keys_read=%llu pending=%u PC=$%04X\n",
                            command_echo ? 1u : 0u, fresh_directory_entry ? 1u : 0u,
                            fresh_prompt_after_directory ? 1u : 0u,
                            (unsigned long long)test_input_driver_read_count(),
                            test_keyboard_pending() ? 1u : 0u, cpu.regs.pc);
                const auto rows = screen_rows();
                for (size_t row = 0; row < rows.size(); ++row) {
                    if (rows[row].find_first_not_of(' ') != std::string::npos) {
                        std::printf("CATALOG row %02zu: %s\n", row, rows[row].c_str());
                    }
                }
            }
        }
    }

    check(cold_start_selector_ready || prodos_prefix_prompt || prodos_prompt,
          "fresh Apple reset reaches a ProDOS startup selector or interactive prompt without Monitor intervention");
    check(prodos_prefix_prompt || cold_start_selector_ready,
          "actual ProDOS startup presents its image-configured prefix prompt or cold-start selector");
    if (prodos_prefix_prompt || prodos_prompt) {
        check(prodos_prompt,
              "accepting /HDD/ and launching BASIC/BASIC.SYSTEM reaches the ProDOS command prompt");
        check(catalog_readback,
              "CATALOG command completion, fresh /BASIC entry, and fresh prompt were observed after input queue drain");
    }
    if (catalog_readback) {
        check(ram_read(0x047F) == 0,
              "normal text-screen and CATALOG activity preserve slot-7 screen-hole state");
    }
    bool pr7_entered_slot = false;
    bool pr7_booted_sector = false;
    if (catalog_readback) {
        // PR#7 is the ordinary Apple II BASIC command that dispatches a slot
        // firmware entry. Submit it at the verified BASIC.SYSTEM prompt in
        // the production slot-7 placement. The alternate slot's identical
        // image was independently booted and exercised through the CPU/RTL
        // diagnostic and recovery path above.
        test_keyboard_type("PR#7\r");
        for (uint64_t step = 0; step < 20000000; ++step) {
            if (cpu.regs.pc == 0xC700 && cpu.exec_state == Exec_State_Fetch) {
                pr7_entered_slot = true;
            }
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch &&
                !test_keyboard_pending()) {
                pr7_booted_sector = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
    }
    if (catalog_readback) {
        check(pr7_entered_slot && pr7_booted_sector && cpu.regs.x.b == 0x70 &&
              ram_read(0x0043) == 0x70,
              "typed BASIC PR#7 reaches the configured slot-7 entry and transfers detected unit $70 in X");
    }
    if (catalog_readback && (!pr7_entered_slot || !pr7_booted_sector)) {
        const auto rows = screen_rows();
        std::printf("PR#7 detail: entered=%u booted=%u PC=$%04X state=%d keys=%zu pending=%u X=$%02X unit=$%02X screen=[%s]\n",
                    pr7_entered_slot ? 1u : 0u, pr7_booted_sector ? 1u : 0u,
                    cpu.regs.pc, cpu.exec_state,
                    test_input_driver_read_count(), test_keyboard_pending() ? 1u : 0u,
                    cpu.regs.x.b, ram_read(0x0043), rows[3].c_str());
    }
    bool pr7_block_matches = pr7_booted_sector;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && pr7_block_matches; ++i) {
        pr7_block_matches = ram_read(0x0800 + i) == original_block0[i];
    }
    if (catalog_readback) {
        check(pr7_block_matches,
              "typed BASIC PR#7 transfers the complete block 0 from the disposable image");
        std::printf("Integrated typed PR#7 slot entry=%u block-0 match=%u X=$%02X\n",
                    pr7_entered_slot, pr7_block_matches, cpu.regs.x.b);
    }

    if (pr7_booted_sector) {
        const uint8_t saved_cold_vector_lo = ram_read(0x03F2);
        const uint8_t saved_cold_vector_hi = ram_read(0x03F3);
        const uint8_t saved_powerup_byte = ram_read(0x03F4);
        ram_write(0x047F, TEST_TRANSPORT_LOCK);
        ram_write(0x04FF, TEST_TRANSPORT_LOCK_HI);
        test_cpu_c0f1_writes = 0;
        cpu_select_entry(cpu, 0xC700);
        bool warm_pr7_booted = false;
        for (uint64_t step = 0; step < 100000; ++step) {
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
                warm_pr7_booted = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        check(!warm_pr7_booted && test_cpu_c0f1_writes == 0 &&
              ram_read(0x047F) == TEST_TRANSPORT_LOCK &&
              ram_read(0x04FF) == TEST_TRANSPORT_LOCK_HI,
              "warm PR#7 after ProDOS startup preserves a fault lock under the live reset vector");
        std::printf("Warm PR#7 reset context: vector=%02X%02X power=%02X booted=%u writes=%u latch=%02X/%02X\n",
                    saved_cold_vector_hi, saved_cold_vector_lo, saved_powerup_byte,
                    warm_pr7_booted ? 1u : 0u, test_cpu_c0f1_writes,
                    ram_read(0x047F), ram_read(0x04FF));
    }
    if (!prodos_prompt && !prodos_prefix_prompt && !cold_start_selector_ready) {
        unsigned text_nonblank = 0;
        for (uint32_t address = 0x0400; address < 0x0800; ++address) {
            if ((mmu_controller_read_16(address) & 0x00FFu) != 0xA0) ++text_nonblank;
        }
        std::printf("ProDOS prompt not observed: PC=$%04X exec_state=%d halt=%d realtime=%d A=$%02X X=$%02X Y=$%02X P=$%02X SP=$%04X request=$%04X MMU=$%05X screen=$%02X $%02X $%02X $%02X\n",
                    cpu.regs.pc, cpu.exec_state, cpu.cpu_halt, cpu.cpu_real_time,
                    cpu.regs.a.b, cpu.regs.x.b, cpu.regs.y.b,
                    cpu.regs.p.b, cpu.regs.sp.w,
                    (unsigned)cpu.addr_req, (unsigned)cpld.MMU.mem_address,
                    (uint8_t)mmu_controller_read_16(0x0400),
                    (uint8_t)mmu_controller_read_16(0x0428),
                    (uint8_t)mmu_controller_read_16(0x07D0),
                    (uint8_t)mmu_controller_read_16(0x07D1));
        std::printf("Text screen nonblank bytes: %u\n", text_nonblank);
        std::printf("Keyboard controller queued=%zu consumed=%zu board_cycles=%u\n",
                    test_input_driver_read_count(), test_keyboard_pending() ? 1u : 0u,
                    test_board_service_cycles);
        std::printf("Text screen bytes:");
        for (uint32_t address = 0x0400; address < 0x0800; ++address) {
            const uint8_t value = (uint8_t)mmu_controller_read_16(address);
            if (value != 0xA0) std::printf(" %03X:%02X", address, value);
        }
        std::printf("\n");
        std::printf("ProDOS state: vector7=$%02X%02X device_count=$%02X device_list=$%02X unit=$%02X ZP=$%02X/$%02X/$%02X/$%02X\n",
                    ram_read(0xBF1F), ram_read(0xBF1E), ram_read(0xBF31),
                    ram_read(0xBF32), ram_read(0x43), ram_read(0x42),
                    ram_read(0x3B), ram_read(0x3C), ram_read(0x3D),
                    ram_read(0x3E), ram_read(0x3F));
        std::printf("Cold startup display mode: 80COL=%u reset context=$%02X/$%02X/$%02X\n",
                    mmu_controller_read_sw_switch(SW_80COL) ? 1u : 0u,
                    ram_read(0x03F2), ram_read(0x03F3), ram_read(0x03F4));
        std::printf("Cold startup bytes: $2000=%02X/%02X/%02X/%02X $11B0=%02X/%02X/%02X/%02X\n",
                    ram_read(0x2000), ram_read(0x2001), ram_read(0x2002), ram_read(0x2003),
                    ram_read(0x11B0), ram_read(0x11B1), ram_read(0x11B2), ram_read(0x11B3));
        for (const auto &row : screen_rows()) {
            if (row.find_first_not_of(' ') != std::string::npos) {
                std::printf("Cold startup row: %s\n", row.c_str());
            }
        }
    }

    // Exercise the dangerous warm-retry window during the very first cold
    // boot: fail the initial read after its request bytes are sent, then
    // re-enter PR#7 with retained RAM and the live page-3 vector. No operator
    // or host latch clear.
    memory_controller_init();
    for (unsigned i = 0; i < ROM_SLOT_SIZE; ++i) {
        ram_write(0x6000u + i, fault_image[i]);
    }
    cpu_init_reset(cpu, cpld);
    test_cpu_fault_mode = CPU_FAULT_AFTER_WRITE;
    test_cpu_fault_threshold = 4;
    bool faulted_cold_entered_slot7 = false;
    bool faulted_cold_booted_sector = false;
    for (uint64_t step = 0; step < 1000000; ++step) {
        if (cpu.regs.pc == 0xC700 && cpu.exec_state == Exec_State_Fetch) {
            faulted_cold_entered_slot7 = true;
        }
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            faulted_cold_booted_sector = true;
            break;
        }
        if (iomem_controller_is_faulted() != FALSE && step > 200000) break;
        if (!cpu_step(cpu, cpld)) break;
    }
    const bool faulted_cold_locked =
        faulted_cold_entered_slot7 && !faulted_cold_booted_sector &&
        iomem_controller_is_faulted() != FALSE &&
        ram_read(0x047F) == TEST_TRANSPORT_LOCK &&
        ram_read(0x04FF) == TEST_TRANSPORT_LOCK_HI &&
        ram_read(0x03F2) == 0x03 && ram_read(0x03F3) == 0xE0 &&
        ram_read(0x03F4) == 0x45;
    if (!faulted_cold_locked) {
        std::printf("Faulted cold detail: entered=%u booted=%u fault=%u active=%u writes=%u PC=$%04X exec=%d halt=%d latch=%02X/%02X reset=%02X/%02X/%02X cycles=%llu\n",
                    faulted_cold_entered_slot7 ? 1u : 0u,
                    faulted_cold_booted_sector ? 1u : 0u,
                    iomem_controller_is_faulted() != FALSE ? 1u : 0u,
                    test_cpu_fault_active ? 1u : 0u,
                    test_cpu_c0f1_writes, cpu.regs.pc, cpu.exec_state, cpu.cpu_halt,
                    ram_read(0x047F), ram_read(0x04FF),
                    ram_read(0x03F2), ram_read(0x03F3), ram_read(0x03F4),
                    (unsigned long long)cpu.cpu_cycles);
    }
    check(faulted_cold_locked,
          "faulted first cold-start READ locks the slot and consumes the cold vector before ProDOS startup");
    test_cpu_fault_mode = CPU_FAULT_NONE;
    test_cpu_fault_active = false;
    test_cpu_c0f1_writes = 0;
    cpu_select_entry(cpu, 0xC700);
    bool faulted_warm_pr7_booted = false;
    for (uint64_t step = 0; step < 100000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            faulted_warm_pr7_booted = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    check(faulted_cold_locked && !faulted_warm_pr7_booted &&
          test_cpu_c0f1_writes == 0 &&
          ram_read(0x047F) == TEST_TRANSPORT_LOCK &&
          ram_read(0x04FF) == TEST_TRANSPORT_LOCK_HI,
          "warm PR#7 after a faulted cold start keeps the lock without another opcode");

    std::printf("Slot 7 firmware CPU/RTL: %u checks, %u failures\n", checks, failures);
    return static_cast<int>(failures);
}

static bool boot_desktop_basic(rtl_access_t &cpu, cpld_data_t &cpld,
                               const slot_bus_device_t &external, bool &iomem_idle)
{
    memory_controller_init();
    cpu_init_reset(cpu, cpld, CPLD_MODE_DESKTOP);
    iomem_idle = true;
    for (unsigned step = 0; step < 500000; ++step) {
        if (!cpu_step(cpu, cpld, &external)) break;
        iomem_idle = iomem_idle && test_cpu_c0f1_writes == 0 &&
                     test_cpu_c0f2_reads == 0;
        if ((step & 0x7F) == 0) {
            const auto rows = screen_rows();
            if (find_prompt_row(rows) < rows.size()) {
                return true;
            }
        }
    }
    std::printf("Desktop BASIC boot stopped at PC=$%04X after %llu cycles\n",
                cpu.regs.pc, (unsigned long long)cpu.cpu_cycles);
    return false;
}

static bool rtl_80_columns(cpld_data_t &cpld)
{
    rtl_model_iterate(0xC01F, TRUE, 0, &cpld.MMU, &cpld.IOU);
    return (cpld.IOU.data_bus & 0x80) != 0;
}

static void test_desktop_basic(rtl_access_t &cpu, cpld_data_t &cpld)
{
    ExternalCardBusFixture a2vga{};
    const auto device = a2vga.device();
    bool iomem_idle;
    const bool basic = boot_desktop_basic(cpu, cpld, device, iomem_idle);
    check(basic, "desktop Apple reset reaches ROM BASIC with no general-purpose cards installed");
    check(iomem_idle, "desktop Apple boot makes no IOMEM poll or mailbox access");
    check(!rtl_80_columns(cpld) && !mmu_controller_read_sw_switch(SW_80COL),
          "Apple BASIC starts with 40 columns in the IOU and independent video observer");

    const char print[] = "PRINT 6*7\r";
    test_keyboard_type(print);
    bool printed = false;
    for (unsigned step = 0; step < 500000 && cpu_step(cpu, cpld, &device); ++step) {
        if ((step & 0x7F) != 0 || test_keyboard_pending()) continue;
        const auto rows = screen_rows();
        const auto prompt = find_prompt_row(rows);
        for (size_t row = 1; row < prompt && prompt < rows.size(); ++row) {
            if (rows[row - 1].find("]PRINT 6*7") != std::string::npos &&
                rows[row].find("42") != std::string::npos) {
                printed = true;
                break;
            }
        }
        if (printed) break;
    }
    check(printed && test_input_driver_read_count() == sizeof(print) - 1,
          "typed PRINT 6*7 renders 42 and a new prompt through the real keyboard path");
    if (!printed) {
        const auto rows = screen_rows();
        for (size_t row = 0; row < rows.size(); ++row) {
            if (rows[row].find_first_not_of(' ') != std::string::npos) {
                std::printf("Desktop PRINT row %02zu [%s]\n", row, rows[row].c_str());
            }
        }
    }

    const char pr3[] = "PR#3\r";
    test_keyboard_type(pr3);
    bool apple_c3 = false;
    bool apple_c8 = false;
    for (unsigned step = 0; step < 500000 && cpu_step(cpu, cpld, &device); ++step) {
        const auto &bus = cpld.MMU;
        if (bus.bus_rd_n == 0 && bus.ram_en_n == 0 &&
            bus.mem_address == 0x70000u + bus.cpu_address) {
            apple_c3 |= bus.cpu_address >= 0xC300 && bus.cpu_address <= 0xC3FF;
            apple_c8 |= bus.cpu_address >= 0xC800 && bus.cpu_address <= 0xCFFF;
        }
        if (apple_c3 && apple_c8 && mmu_controller_read_sw_switch(SW_80COL) &&
            !test_keyboard_pending()) break;
    }
    const bool eighty = rtl_80_columns(cpld) && mmu_controller_read_sw_switch(SW_80COL);
    check(apple_c3 && apple_c8 && eighty && test_input_driver_read_count() == sizeof(pr3) - 1,
          "typed PR#3 executes the internal C3/C8 firmware and enables 80-column mode");

    const uint16_t output_after_pr3 = static_cast<uint16_t>(
        ram_read(0x0036u) | (static_cast<uint16_t>(ram_read(0x0037u)) << 8));
    const char pr0[] = "PR#0\r";
    test_keyboard_type(pr0);
    bool pr0_echoed = false;
    bool prompt_after_pr0 = false;
    for (unsigned step = 0; step < 500000 && cpu_step(cpu, cpld, &device); ++step) {
        if ((step & 0x7F) != 0 || test_keyboard_pending()) continue;
        const auto rows = screen_rows();
        for (const auto &row : rows) {
            if (row.find("PR#0") != std::string::npos) {
                pr0_echoed = true;
            } else if (pr0_echoed && row.find(']') != std::string::npos) {
                prompt_after_pr0 = true;
            }
        }
        if (prompt_after_pr0) break;
    }
    const uint16_t output_after_pr0 = static_cast<uint16_t>(
        ram_read(0x0036u) | (static_cast<uint16_t>(ram_read(0x0037u)) << 8));
    check(prompt_after_pr0 && test_input_driver_read_count() == sizeof(pr0) - 1 &&
          output_after_pr0 == output_after_pr3,
          "typed PR#0 returns to BASIC and preserves the active slot-3 output vector");
    std::printf("Desktop BASIC %s, PRINT 6*7 %s, PR#3 C3=%u C8=%u 80COL=%u, "
                "PR#0 prompt=%u COUT=%04X/%04X\n",
                basic ? "prompt reached" : "prompt missing", printed ? "returned 42" : "missing result",
                apple_c3, apple_c8, eighty, prompt_after_pr0, output_after_pr3, output_after_pr0);
}

static void test_desktop_card_diagnostic(rtl_access_t &cpu, cpld_data_t &cpld)
{
    ExternalCardBusFixture bus{4};
    const auto device = bus.device();
    auto &card = bus.card(4);
    const uint8_t entry[] = {
        0xA9, 0xA5,        // LDA #$A5
        0x8D, 0xC5, 0xC0,  // STA $C0C5 (slot 4 DEVSEL)
        0xAD, 0xC5, 0xC0,  // LDA $C0C5
        0x8D, 0x00, 0x60,  // STA $6000
        0x4C, 0x00, 0xC8   // JMP $C800 (slot 4 IOSTB)
    };
    const uint8_t expansion[] = {
        0xA9, 0x5A,        // LDA #$5A
        0x8D, 0x01, 0x60,  // STA $6001
        0x60               // RTS to BASIC
    };
    std::copy(std::begin(entry), std::end(entry), card.slot_rom.begin());
    std::copy(std::begin(expansion), std::end(expansion), card.expansion_rom.begin());
    bool iomem_idle;
    const bool basic = boot_desktop_basic(cpu, cpld, device, iomem_idle);
    check(basic && rom_backing_read(0x4000, nullptr) != entry[0],
          "diagnostic starts in BASIC with a card-local slot-4 ROM independent of onboard SRAM");

    const unsigned entries_before = card.slot_entries;
    const unsigned expansion_before = card.expansion_reads;
    const char call[] = "CALL -15360\r"; // $C400
    test_keyboard_type(call);
    bool returned = false;
    for (unsigned step = 0; step < 500000 && cpu_step(cpu, cpld, &device); ++step) {
        if ((step & 0x7F) != 0 || test_keyboard_pending() || ram_read(0x6001) != 0x5A) continue;
        const auto rows = screen_rows();
        if (find_prompt_row(rows) < rows.size()) {
            returned = true;
            break;
        }
    }
    check(returned && test_input_driver_read_count() == sizeof(call) - 1,
          "typed BASIC CALL executes card ROM and returns to BASIC");
    check(ram_read(0x6000) == 0xA5 && ram_read(0x6001) == 0x5A && card.io.bytes[5] == 0xA5,
          "external register readback and expansion program produce the two RAM sentinels");
    check(card.slot_entries > entries_before && card.expansion_reads > expansion_before &&
          card.io.reads == 1 && card.io.writes == 1,
          "CPU diagnostic has card-local IOSEL and IOSTB fetches and one DEVSEL read/write pair");
    std::printf("Desktop slot 4 CALL ROM fetches=%u IOSTB reads=%u DEVSEL reads=%u writes=%u RAM=%02X/%02X\n",
                card.slot_entries - entries_before, card.expansion_reads - expansion_before,
                card.io.reads, card.io.writes, ram_read(0x6000), ram_read(0x6001));
}

static void test_desktop_disk_ii(rtl_access_t &cpu, cpld_data_t &cpld, const char *disk_root)
{
    std::array<uint8_t, 256> boot_sector;
    const std::string path = std::string(disk_root) + "/discs/solo-flight.dsk";
    const bool media_ready = read_bytes(path, 0, boot_sector.data(), boot_sector.size()) &&
                             filesys_drv_test_set_root(disk_root);
    check(media_ready, "desktop Disk II fixture uses an isolated media copy");
    if (!media_ready) return;

    memory_controller_init();
    disc_drive_init();
    cpu_init_reset(cpu, cpld, CPLD_MODE_DESKTOP);
    struct DiskReads {
        unsigned rom = 0;
        unsigned track = 0;
    } reads;
    const slot_bus_device_t device{
        &reads,
        [](void *context, const slot_bus_cycle_t *cycle, uint8_t *data_out) -> bool_t {
            auto &reads = *static_cast<DiskReads *>(context);
            const bool_t drives = disk_ii_slot.access(disk_ii_slot.context, cycle, data_out);
            if (drives && !cycle->iosel_n) ++reads.rom;
            if (drives && !cycle->devsel_n && cycle->address == 0xC0EC) ++reads.track;
            return drives;
        },
        disk_ii_slot.tick
    };
    bool entered_slot6 = false;
    bool booted = false;
    for (unsigned step = 0; step < 8000000; ++step) {
        if (cpu.exec_state == Exec_State_Fetch) {
            entered_slot6 |= cpu.regs.pc == 0xC600;
            if (cpu.regs.pc == 0x0801) {
                booted = true;
                break;
            }
        }
        if (!cpu_step(cpu, cpld, &device)) break;
    }
    bool matches = booted;
    for (unsigned offset = 0; offset < boot_sector.size() && matches; ++offset) {
        matches = ram_read(0x0800 + offset) == boot_sector[offset];
    }
    check(entered_slot6 && booted && cpu.regs.x.b == 0x60 && reads.rom != 0 && reads.track != 0,
          "desktop cold boot enters the real Disk II card ROM and reads through slot-6 DEVSEL");
    check(matches, "external Disk II loads all 256 original sector bytes before entering $0801");
    std::printf("Desktop Disk II C600=%u 0801=%u ROM reads=%u track reads=%u sector=%s X=$%02X last PC=$%04X\n",
                entered_slot6, booted, reads.rom, reads.track, matches ? "match" : "mismatch",
                cpu.regs.x.b, cpu.regs.pc);
}

int run_desktop_cpu_test(const char *scenario)
{
    checks = 0;
    failures = 0;
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    const bool firmware = rom_firmware_init() != FALSE;
    check(firmware, "desktop verification loads the normal onboard ROM image");
    if (firmware) {
        if (std::strcmp(scenario, "basic") == 0) {
            test_desktop_basic(cpu, cpld);
        } else if (std::strcmp(scenario, "card") == 0) {
            test_desktop_card_diagnostic(cpu, cpld);
        } else {
            test_desktop_disk_ii(cpu, cpld, scenario);
        }
    }
    std::printf("Desktop M07 %s CPU: %u checks, %u failures\n",
                scenario[0] == '/' ? "Disk II" : scenario, checks, failures);
    return static_cast<int>(failures);
}
