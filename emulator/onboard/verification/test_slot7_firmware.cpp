// Run slot-7 boot and diagnostics with real 65C02 execution through the
// default consolidated RTL model and the production C0Fx/SPI HDD transport.
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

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

extern "C" {
void filesys_drv_test_limit_next_write(uint32_t max_bytes);
}

extern "C" {
#include "embedded.h"
#include "mmu_controller.h"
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
    bus.MMU.mem_address = address;
    return memory_controller_access(&bus, address, TRUE, 0);
}

static bool ram_write(uint32_t address, uint8_t value)
{
    if (address >= RAM_MEMORY_SIZE) return false;
    cpld_data_t bus{};
    bus.MMU.bus_rd_n = TRUE;
    bus.MMU.bus_wr_n = FALSE;
    bus.MMU.ram_en_n = FALSE;
    bus.MMU.mem_address = address;
    (void)memory_controller_access(&bus, address, FALSE, value);
    return true;
}

static std::vector<std::string> screen_rows(void)
{
    std::vector<std::string> rows(24, std::string(40, ' '));
    for (unsigned row = 0; row < rows.size(); ++row) {
        const uint16_t base = static_cast<uint16_t>(0x0400 +
            ((row & 7u) * 0x80u) + ((row >> 3u) * 0x28u));
        for (unsigned column = 0; column < rows[row].size(); ++column) {
            const uint8_t value = static_cast<uint8_t>(mmu_controller_read_16(base + column)) & 0x7Fu;
            rows[row][column] = value >= 0x20 && value <= 0x7E
                              ? static_cast<char>(value) : ' ';
        }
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

static bool screen_contains_text(const char *text)
{
    return rows_contain_text(screen_rows(), text);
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

static void cpu_init(rtl_access_t &cpu, cpld_data_t &cpld, uint16_t entry)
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
    rtl_model_reset();
    std::memset(&cpu, 0, sizeof(cpu));
    std::memset(&cpld, 0, sizeof(cpld));
    rtl_model_state_reset(&cpld);
    if (!onboard_transport_startup(&cpld)) {
        check(false, "production SPI/IOMEM/HDD startup succeeds before CPU execution");
    }
    mmu_controller_init();

    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    cpu.regs.pc = entry;
}

static bool cpu_step(rtl_access_t &cpu, cpld_data_t &cpld)
{
    board_service_cpu_cycle(&cpu, &cpld);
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
        // Freeze the normal SPI request producer at the established external
        // controller boundary. A transaction already completing is collected,
        // then no next command can start; production code is unchanged.
        cpld.IOU.spi_pending = TRUE;
    }
    if (++test_board_service_cycles == 5) {
        test_board_service_cycles = 0;
        keyboard_controller_process();
    }
    return cpu.cpu_halt == CPU_HALT_NONE;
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
           image[0x070FF] == 0x40 && image[0x07800] != 0 &&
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
    rtl_model_reset();
    std::memset(&cpld, 0, sizeof(cpld));
    rtl_model_state_reset(&cpld);
    spi_controller_init();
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
                                          uint8_t *slot1_rom, const uint8_t *fault_image,
                                          const std::string &cpu_image,
                                          const std::vector<uint8_t> &original_block0)
{
    std::memcpy(slot1_rom, fault_image, ROM_SLOT_SIZE);

    memory_controller_init();
    cpu_init(cpu, cpld, 0xC100);
    test_cpu_fault_mode = CPU_FAULT_AFTER_WRITE;
    test_cpu_fault_threshold = 8; // opcode, three parameters, then four payload bytes
    const bool partial_write_returned = run_until_ram_marker(cpu, cpld, 0x0322, 0xA5, 2000000);
    const uint64_t partial_write_wait_cycles = cpu.cpu_cycles - test_cpu_fault_cycle;
    const bool partial_write_controller_fault = wait_for_iomem_fault(cpu, cpld, 20000);
    check(partial_write_returned && ram_read(0x0320) == 0x27 &&
          (ram_read(0x0321) & 1u) != 0 && test_cpu_c0f1_writes >= 8 &&
          partial_write_controller_fault && partial_write_wait_cycles < 100000,
          "CPU partial WRITE times out below the IOMEM phase deadline and returns a persistent transport error");
    if (!partial_write_returned || ram_read(0x0320) != 0x27 ||
        (ram_read(0x0321) & 1u) == 0 || test_cpu_c0f1_writes < 8 ||
        !partial_write_controller_fault || partial_write_wait_cycles >= 100000) {
        std::printf("Partial WRITE detail: marker=%02X result=%02X flags=%02X port_writes=%u iomem_fault=%u local_wait_cycles=%llu\n",
                    ram_read(0x0322), ram_read(0x0320), ram_read(0x0321),
                    test_cpu_c0f1_writes, iomem_controller_is_faulted() ? 1u : 0u,
                    (unsigned long long)partial_write_wait_cycles);
    }
    std::vector<uint8_t> block_after_partial(HDD_BLOCK_SIZE);
    check(read_bytes(cpu_image, 0, block_after_partial.data(), block_after_partial.size()) &&
          block_after_partial == original_block0,
          "incomplete CPU WRITE never reaches the disposable HDD storage callback");

    const bool first_mailbox_reset = reset_mailbox_without_transport_recovery(cpld);
    test_cpu_c0f1_writes = 0;
    test_cpu_fault_mode = CPU_FAULT_NONE;
    test_cpu_fault_active = false;
    cpu_select_entry(cpu, 0xC1A0);
    const bool first_repeat_returned = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
    check(first_mailbox_reset && first_repeat_returned && ram_read(0x0323) == 0x27 &&
          (ram_read(0x0324) & 1u) != 0 && ram_read(0x0325) == 0 &&
          test_cpu_c0f1_writes == 0,
          "second driver invocation before recovery returns immediately without sending an opcode");
    if (!first_mailbox_reset || !first_repeat_returned || test_cpu_c0f1_writes != 0) {
        std::printf("Partial WRITE repeat detail: reset=%u returned=%u result=%02X flags=%02X marker=%02X port_writes=%u\n",
                    first_mailbox_reset ? 1u : 0u, first_repeat_returned ? 1u : 0u,
                    ram_read(0x0323), ram_read(0x0324), ram_read(0x0326),
                    test_cpu_c0f1_writes);
    }

    memory_controller_init();
    cpu_init(cpu, cpld, 0xC700);
    bool first_restart_booted = false;
    for (uint64_t step = 0; step < 1000000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            first_restart_booted = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    cpu_select_entry(cpu, 0xC1A0);
    const bool first_restart_status = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
    check(first_restart_booted && first_restart_status && ram_read(0x0323) == 0 &&
          (ram_read(0x0324) & 1u) == 0,
          "a coordinated full restart through Slot 7 boot clears the lock and allows STATUS");

    memory_controller_init();
    cpu_init(cpu, cpld, 0xC160);
    test_cpu_fault_mode = CPU_FAULT_AFTER_READ;
    test_cpu_fault_threshold = 4; // ACK plus status and both response-length bytes
    const bool stalled_read_returned = run_until_ram_marker(cpu, cpld, 0x0332, 0x5A, 2000000);
    const uint64_t stalled_read_wait_cycles = cpu.cpu_cycles - test_cpu_fault_cycle;
    const bool stalled_read_controller_fault = wait_for_iomem_fault(cpu, cpld, 20000);
    check(stalled_read_returned && ram_read(0x0330) == 0x27 &&
          (ram_read(0x0331) & 1u) != 0 && test_cpu_c0f2_reads >= 4 &&
          stalled_read_controller_fault && stalled_read_wait_cycles < 100000,
          "CPU READ with a stalled post-header response returns below the phase deadline and latches uncertain framing");
    if (!stalled_read_returned || ram_read(0x0330) != 0x27 ||
        (ram_read(0x0331) & 1u) == 0 || test_cpu_c0f2_reads < 4 ||
        !stalled_read_controller_fault || stalled_read_wait_cycles >= 100000) {
        std::printf("Stalled READ detail: marker=%02X result=%02X flags=%02X port_reads=%u iomem_fault=%u local_wait_cycles=%llu\n",
                    ram_read(0x0332), ram_read(0x0330), ram_read(0x0331),
                    test_cpu_c0f2_reads, iomem_controller_is_faulted() ? 1u : 0u,
                    (unsigned long long)stalled_read_wait_cycles);
    }

    const bool second_mailbox_reset = reset_mailbox_without_transport_recovery(cpld);
    test_cpu_c0f1_writes = 0;
    test_cpu_fault_mode = CPU_FAULT_NONE;
    test_cpu_fault_active = false;
    cpu_select_entry(cpu, 0xC1A0);
    const bool second_repeat_returned = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
    check(second_mailbox_reset && second_repeat_returned && ram_read(0x0323) == 0x27 &&
          (ram_read(0x0324) & 1u) != 0 && ram_read(0x0325) == 0 &&
          test_cpu_c0f1_writes == 0,
          "post-response-fault call sends no new opcode until full coordinated recovery");
    if (!second_mailbox_reset || !second_repeat_returned || test_cpu_c0f1_writes != 0) {
        std::printf("Stalled READ repeat detail: reset=%u returned=%u result=%02X flags=%02X marker=%02X port_writes=%u\n",
                    second_mailbox_reset ? 1u : 0u, second_repeat_returned ? 1u : 0u,
                    ram_read(0x0323), ram_read(0x0324), ram_read(0x0326),
                    test_cpu_c0f1_writes);
    }

    memory_controller_init();
    cpu_init(cpu, cpld, 0xC700);
    bool second_restart_booted = false;
    for (uint64_t step = 0; step < 1000000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            second_restart_booted = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    cpu_select_entry(cpu, 0xC1A0);
    const bool second_restart_status = run_until_ram_marker(cpu, cpld, 0x0326, 0x5A, 100000);
    check(second_restart_booted && second_restart_status && ram_read(0x0323) == 0 &&
          (ram_read(0x0324) & 1u) == 0,
          "full controller/Apple restart recovers the stalled response and permits a new operation");

    std::printf("Slot 7 transport wait cycles: partial-WRITE=%llu stalled-READ=%llu (firmware bound < 100000)\n",
                (unsigned long long)partial_write_wait_cycles,
                (unsigned long long)stalled_read_wait_cycles);
}

int run_slot7_firmware_tests(cpld_data_t *shared_cpld,
                             const char *fixture_root,
                             const char *original_image)
{
    (void)shared_cpld;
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
    check(slot7_image[0] == 0xA2 && slot7_image[1] == 0x20 &&
          slot7_image[3] == 0x00 && slot7_image[5] == 0x03,
          "slot-7 boot signature is at IOSEL offsets C701/C703/C705");
    check(slot7_image[0xFC] == 0 && slot7_image[0xFD] == 0 &&
          slot7_image[0xFE] == 0x07 && slot7_image[0xFF] == 0x40,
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
    const std::string flash_image = cpu_root + "/slot7-flash.bin";
    check(mkdir_if_missing(cpu_root) && mkdir_if_missing(cpu_hdd_dir),
          "create a separate disposable disk-image directory for CPU tests");
    check(copy_file(original_image, cpu_image),
          "copy the protected original HDD image before CPU boot/write verification");

    std::vector<uint8_t> original_block0(HDD_BLOCK_SIZE);
    check(read_bytes(original_image, 0, original_block0.data(), original_block0.size()),
          "read block 0 from the protected source image for later comparison");

    uint8_t *slot7_rom = rom_backing_slot_buffer(7);
    uint8_t *slot1_rom = rom_backing_slot_buffer(1);
    check(slot7_rom != nullptr && slot1_rom != nullptr,
          "runtime ROM buffers exist for slot 1 diagnostic and slot 7 firmware");
    if (slot7_rom == nullptr || slot1_rom == nullptr) return static_cast<int>(failures + 1);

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
    check(rom_backing_write_image(flash_image.c_str()) == 0 &&
          check_production_export(flash_image, slot7_image),
          "normal 128 KiB export contains only the intended production ROM and leaves other slots reserved");
    std::memcpy(slot1_rom, export_fixture_image, sizeof(export_fixture_image));
    memory_controller_init();
    check(rom_backing_write_image(flash_image.c_str()) == 0 &&
          check_export(flash_image, slot7_image, export_fixture_image),
          "separate verification export adds only the dedicated slot-1 fixture to production ROM");

    cpld_data_t cpld{};
    rtl_access_t cpu{};

    memory_controller_init();
    cpu_init(cpu, cpld, 0xC700);
    bool booted_to_sector = false;
    const uint64_t boot_step_limit = 20000000;
    for (uint64_t step = 0; step < boot_step_limit; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch &&
            cpu.cpu_cycles != 0) {
            booted_to_sector = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    check(booted_to_sector,
          "actual 65C02 slot-7 boot reads block 0 before jumping to $0801");
    bool boot_sector_matches = booted_to_sector;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && boot_sector_matches; ++i) {
        boot_sector_matches = ram_read(0x0800 + i) == original_block0[i];
    }
    check(boot_sector_matches,
          "all 512 block-0 bytes reached RAM through CPU, mailbox, SPI and consolidated RTL");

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

    // Execute the complete diagnostic in RAM through the same actual processor
    // and RTL path; only the small transport fault clients occupy slot-1 ROM.
    memory_controller_init();
    for (unsigned i = 0; i < sizeof(diagnostic_image); ++i) {
        ram_write(0x6000u + i, diagnostic_image[i]);
    }
    cpu_init(cpu, cpld, 0x6000);
    const bool diagnostic_done = run_until_ram_marker(cpu, cpld, 0x0313, 0xA5, 30000000);
    if (!diagnostic_done) {
        std::printf("CPU diagnostic stopped at PC=$%04X exec_state=%d halt=%d marker=$%02X command=$%02X unit=$%02X\n",
                    cpu.regs.pc, cpu.exec_state, cpu.cpu_halt, ram_read(0x0313),
                    ram_read(0x0042), ram_read(0x0043));
    }
    check(diagnostic_done,
          "CPU diagnostic completes STATUS, READ, controlled WRITE and error calls");
    check(ram_read(0x0300) == 0 && ram_read(0x0301) == 0x00 &&
          ram_read(0x0302) == 0x40 && (ram_read(0x0303) & 1) == 0,
          "ProDOS STATUS returns 0x4000 blocks, A=0 and carry clear");
    check(ram_read(0x0304) == 0 && (ram_read(0x0305) & 1) == 0,
          "ProDOS READ returns success on the actual CPU execution path");
    check(ram_read(0x0306) == 0 && (ram_read(0x0307) & 1) == 0,
          "ProDOS WRITE waits for completed storage and returns success");
    check(ram_read(0x0308) == 0 && (ram_read(0x0309) & 1) == 0,
          "READ after WRITE returns success through the same mailbox path");
    check(ram_read(0x030A) == 0x27 && (ram_read(0x030B) & 1) != 0,
          "out-of-range block maps to ProDOS I/O error with carry set");
    check(ram_read(0x030C) == 0 && (ram_read(0x030D) & 1) == 0,
          "fully consumed out-of-range error leaves the next STATUS request synchronized");
    check(ram_read(0x030E) == 0x28 && (ram_read(0x030F) & 1) != 0,
          "absent ProDOS drive 2 maps to No Device with carry set");
    check(ram_read(0x0310) == 0x27 && (ram_read(0x0311) & 1) != 0,
          "unsupported FORMAT returns a ProDOS I/O error");
    check(ram_read(0x0314) == 0x5A && ram_read(0x0315) == 0xA5 &&
          ram_read(0x0316) == 0x69 && ram_read(0x0317) == 0x96,
          "READ and WRITE preserve the caller's X/Y registers");
    if (ram_read(0x0314) != 0x5A || ram_read(0x0315) != 0xA5 ||
        ram_read(0x0316) != 0x69 || ram_read(0x0317) != 0x96) {
        std::printf("Caller register detail: READ X/Y=$%02X/$%02X WRITE X/Y=$%02X/$%02X\n",
                    ram_read(0x0314), ram_read(0x0315),
                    ram_read(0x0316), ram_read(0x0317));
    }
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
          "nonaligned ProDOS buffer receives every byte of block 0 across page boundaries");
    check(write_readback_matches,
          "nonaligned 512-byte write/readback preserves both distinct byte patterns");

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

    verify_cpu_transport_recovery(cpu, cpld, slot1_rom, fault_image,
                                  cpu_image, original_block0);

    // Test runtime write protection after the successful writable-media pass.
    const bool made_read_only = chmod(cpu_image.c_str(), 0444) == 0;
    check(made_read_only, "make only the disposable CPU-test image read-only");
    if (made_read_only) {
        std::memcpy(slot1_rom, readonly_image, sizeof(readonly_image));
        memory_controller_init();
        cpu_init(cpu, cpld, 0xC100);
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
        cpu_init(cpu, cpld, 0xC700);
        bool booted_without_media = false;
        for (uint64_t step = 0; step < 100000; ++step) {
            if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
                booted_without_media = true;
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        check(!booted_without_media && ram_read(0x0800) == 0xA0,
              "missing-media boot fails closed without jumping to uninitialized $0800 RAM");
        check(filesys_drv_test_set_root(cpu_root.c_str()) != FALSE,
              "restore the disposable writable media root after boot-error verification");
    }

    // The diagnostic client occupies slot 1 while the driver tests run. Remove
    // it before a real ProDOS boot so expansion-ROM probing sees an empty slot.
    std::memset(slot1_rom, 0, ROM_SLOT_SIZE);
    memory_controller_init();
    cpu_init(cpu, cpld, 0xC700);
    bool prompt_boot_started = false;
    for (uint64_t step = 0; step < 50000000; ++step) {
        if (cpu.regs.pc == 0x0801 && cpu.exec_state == Exec_State_Fetch) {
            prompt_boot_started = true;
            break;
        }
        if (!cpu_step(cpu, cpld)) break;
    }
    bool prodos_prefix_prompt = false;
    bool prodos_prompt = false;
    bool catalog_readback = false;
    if (prompt_boot_started) {
        for (uint64_t step = 0; step < 50000000; ++step) {
            if (cpu.regs.pc == 0x2000 && cpu.exec_state == Exec_State_Fetch) {
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        for (uint64_t step = 0; step < 50000000; ++step) {
            if ((step & 0x0FFFu) == 0 &&
                (screen_contains_text("ENTER PREFIX") || screen_contains_prompt())) {
                prodos_prefix_prompt = screen_contains_text("ENTER PREFIX");
                prodos_prompt = screen_contains_prompt();
                break;
            }
            if (!cpu_step(cpu, cpld)) break;
        }
        if (prodos_prefix_prompt && !prodos_prompt) {
            // This source image keeps BASIC.SYSTEM under /BASIC. Select that
            // prefix through the Apple keyboard data/strobe registers.
            test_keyboard_type("\rBASIC/BASIC.SYSTEM\r");
            uint32_t wait_for_command_prompt = 0;
            for (uint64_t step = 0; step < 5000000; ++step) {
                if ((step & 0x0FFFu) == 0 && screen_contains_prompt() &&
                    !test_keyboard_pending()) {
                    prodos_prompt = true;
                    break;
                }
                if (!cpu_step(cpu, cpld)) break;
                if (cpu.regs.pc == 0xC27E) {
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
                        !test_keyboard_pending() && cpu.regs.pc == 0xC27E) {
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
                fresh_prompt_after_directory && cpu.regs.pc == 0xC27E &&
                test_input_driver_read_count() == std::strlen("CATALOG /HDD/BASIC\r");
            catalog_readback = fresh_prompt_after_directory;
            check(test_input_driver_read_count() == std::strlen("CATALOG /HDD/BASIC\r") &&
                  !test_keyboard_pending(),
                  "all CATALOG command keys arrived through the production keyboard input boundary");
            check(fresh_directory_entry,
                  "CATALOG produced a changed post-command BASIC.SYSTEM directory row");
            check(fresh_prompt_after_directory,
                  "the ProDOS prompt execution loop resumed after the fresh directory result");
            if (!catalog_readback) {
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
    check(prodos_prefix_prompt,
          "actual ProDOS system-file execution reaches its interactive prefix prompt");
    check(prodos_prompt,
          "accepting /HDD/ and launching BASIC/BASIC.SYSTEM reaches the ProDOS command prompt");
    check(catalog_readback,
          "CATALOG command completion, fresh /BASIC entry, and fresh prompt were observed after input queue drain");
    bool pr7_entered_slot = false;
    bool pr7_booted_sector = false;
    if (catalog_readback) {
        // PR#7 is the ordinary Apple II BASIC command that dispatches a slot
        // firmware entry. Submit it at BASIC.SYSTEM's actual command prompt.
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
    check(pr7_entered_slot && pr7_booted_sector,
          "typed BASIC PR#7 reaches the physical slot-7 entry and boots to $0801");
    bool pr7_block_matches = pr7_booted_sector;
    for (unsigned i = 0; i < HDD_BLOCK_SIZE && pr7_block_matches; ++i) {
        pr7_block_matches = ram_read(0x0800 + i) == original_block0[i];
    }
    check(pr7_block_matches,
          "normal monitor PR#7 boot transfers the complete block 0 from the disposable image");
    if (catalog_readback && !pr7_booted_sector) {
        const auto rows = screen_rows();
        std::printf("PR#7 detail: PC=$%04X state=%d slot=%u key_pending=%u keys_read=%llu screen=[%s]\n",
                    cpu.regs.pc, cpu.exec_state,
                    pr7_entered_slot ? 1u : 0u, test_keyboard_pending() ? 1u : 0u,
                    (unsigned long long)test_input_driver_read_count(), rows[23].c_str());
    }
    if (!prodos_prompt) {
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
    }

    std::printf("Slot 7 firmware CPU/RTL: %u checks, %u failures\n", checks, failures);
    return static_cast<int>(failures);
}
