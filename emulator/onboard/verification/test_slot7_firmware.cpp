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
#include "memory_controller.h"
#include "onboard_transport.h"
#include "rom_backing.h"
#include "rtl_model.h"
#include "spi_controller.h"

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
static std::string test_keyboard_queue;
static size_t test_keyboard_position;
static bool test_keyboard_strobe;
static uint32_t test_keyboard_polls;
static uint32_t test_keyboard_deliveries;
static uint32_t test_keyboard_clears;

static void test_keyboard_type(const char *text)
{
    test_keyboard_queue = text == nullptr ? "" : text;
    test_keyboard_position = 0;
    test_keyboard_strobe = false;
    test_keyboard_polls = 0;
    test_keyboard_deliveries = 0;
    test_keyboard_clears = 0;
}

static bool test_keyboard_pending(void)
{
    return test_keyboard_position < test_keyboard_queue.size();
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
    uint8_t value = 0;
    if (!memory_controller_test_ram_read(address, &value)) {
        ++failures;
        std::printf("FAIL: test RAM inspection address $%05X is out of range\n", address);
    }
    return value;
}

static bool screen_contains(uint8_t character)
{
    for (uint32_t address = 0x0400; address < 0x0800; ++address) {
        if ((mmu_controller_read_16(address) & 0x00FFu) == character) return true;
    }
    return false;
}

static bool screen_contains_text(const char *text)
{
    if (text == nullptr || text[0] == '\0') return false;
    size_t matched = 0;
    const size_t length = std::strlen(text);
    for (uint32_t address = 0x0400; address < 0x0800; ++address) {
        uint8_t value = (uint8_t)mmu_controller_read_16(address) & 0x7F;
        if (value == (uint8_t)text[matched]) {
            if (++matched == length) return true;
        } else {
            matched = value == (uint8_t)text[0] ? 1 : 0;
        }
    }
    return false;
}

static void cpu_init(rtl_access_t &cpu, cpld_data_t &cpld, uint16_t entry)
{
    test_keyboard_type(nullptr);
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
    rtl_cpu_execute(&cpu);
    if (cpu.cpu_halt != CPU_HALT_NONE) return false;

    spi_controller_process(&cpld);
    iomem_controller_process();
    const bool is_read = cpu.instr_state != Instr_State_BusWrite;
    rtl_model_iterate(cpu.addr_req, is_read, cpu.data_xfer, &cpld.MMU, &cpld.IOU);
    mmu_controller_access((uint16_t)cpu.addr_req, cpu.data_xfer, is_read ? TRUE : FALSE);
    cpu.data_xfer = memory_controller_access(&cpld, cpu.addr_req, is_read, cpu.data_xfer);
    // Model the Apple keyboard's $C000 data/strobe and $C010 clear behavior.
    // HDD requests continue through the real firmware, SPI, IOMEM and RTL path.
    if (is_read && cpu.addr_req == 0xC000) {
        ++test_keyboard_polls;
        if (test_keyboard_pending()) {
            cpu.data_xfer = (uint8_t)(0x80 | (test_keyboard_queue[test_keyboard_position] & 0x7F));
            test_keyboard_strobe = true;
            ++test_keyboard_deliveries;
        }
    } else if (cpu.addr_req == 0xC010) {
        if (test_keyboard_strobe) {
            ++test_keyboard_position;
            test_keyboard_strobe = false;
            ++test_keyboard_clears;
        }
    }
    rtl_cpu_complete(&cpu);
    memory_controller_tick(&cpld, cpu.cpu_cycles);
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
    return std::memcmp(&image[0x07000], slot7, ROM_SLOT_SIZE) == 0 &&
           std::memcmp(&image[0x01000], slot1, ROM_SLOT_SIZE) == 0 &&
           image[0x07001] == 0x20 && image[0x07003] == 0x00 &&
           image[0x07005] == 0x03 && image[0x070FC] == 0x00 &&
           image[0x070FD] == 0x00 && image[0x070FE] == 0x07 &&
           image[0x070FF] == 0x40 && image[0x07800] != 0 &&
           std::all_of(image.begin() + 0x07100, image.begin() + 0x07800,
                       [](uint8_t byte) { return byte == 0; }) &&
           std::all_of(image.begin() + 0x10000, image.end(),
                       [](uint8_t byte) { return byte == 0; });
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
    uint8_t readonly_image[ROM_SLOT_SIZE] = {};
    uint8_t error_image[ROM_SLOT_SIZE];
    int syntax_result;
    const char *slot7_files[] = {"firmware/harddrive/slot7_hdd.asm"};
    const char *diagnostic_files[] = {"firmware/harddrive/slot7_cpu_diagnostic.asm"};
    const char *readonly_files[] = {"firmware/harddrive/slot7_cpu_readonly_diagnostic.asm"};
    const char *bad_files[] = {"firmware/harddrive/verification/xa_bad_syntax.asm"};
    const char *overflow_files[] = {"firmware/harddrive/verification/xa_overflow.asm"};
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
    check(assembler_to_mem(readonly_files, 1, readonly_image,
                           sizeof(readonly_image)) == Asm_NoError,
          "embedded XA assembles the separate slot-1 write-protect probe");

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
    std::memcpy(slot7_rom, slot7_image, sizeof(slot7_image));
    std::memcpy(slot1_rom, diagnostic_image, sizeof(diagnostic_image));

    check(filesys_drv_test_set_root(cpu_root.c_str()) != FALSE,
          "select only the disposable CPU-test media root");
    memory_controller_init();
    check(rom_backing_write_image(flash_image.c_str()) == 0 &&
          check_export(flash_image, slot7_image, diagnostic_image),
          "128 KiB export places slot 7 at 07000/07800 with zero gap and tail");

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

    // Execute a diagnostic ROM client through the same actual processor and
    // RTL path. Restart clears all mailbox/SPI protocol state before requests.
    memory_controller_init();
    cpu_init(cpu, cpld, 0xC100);
    const bool diagnostic_done = run_until_ram_marker(cpu, cpld, 0x0311, 0xA5, 30000000);
    if (!diagnostic_done) {
        std::printf("CPU diagnostic stopped at PC=$%04X exec_state=%d halt=%d marker=$%02X command=$%02X unit=$%02X\n",
                    cpu.regs.pc, cpu.exec_state, cpu.cpu_halt, ram_read(0x0311),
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
    check(ram_read(0x030C) == 0x28 && (ram_read(0x030D) & 1) != 0,
          "absent ProDOS drive 2 maps to No Device with carry set");
    check(ram_read(0x030E) == 0x27 && (ram_read(0x030F) & 1) != 0,
          "unsupported FORMAT returns a ProDOS I/O error");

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
                (screen_contains_text("ENTER PREFIX") || screen_contains(0xDD))) {
                prodos_prefix_prompt = screen_contains_text("ENTER PREFIX");
                prodos_prompt = screen_contains(0xDD);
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
                if ((step & 0x0FFFu) == 0 && screen_contains(0xDD)) {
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
            test_keyboard_type("CATALOG /HDD/BASIC\r");
            uint32_t wait_for_catalog = 0;
            for (uint64_t step = 0; step < 5000000; ++step) {
                if ((step & 0x0FFFu) == 0 && screen_contains_text("BASIC.SYSTEM")) {
                    catalog_readback = true;
                    break;
                }
                if (!cpu_step(cpu, cpld)) break;
                if (cpu.regs.pc == 0xC27E) {
                    if (++wait_for_catalog >= 1024) break;
                } else {
                    wait_for_catalog = 0;
                }
            }
        }
    }
    check(prodos_prefix_prompt,
          "actual ProDOS system-file execution reaches its interactive prefix prompt");
    check(prodos_prompt,
          "accepting /HDD/ and launching BASIC/BASIC.SYSTEM reaches the ProDOS command prompt");
    check(catalog_readback,
          "CATALOG reads the /BASIC directory through ProDOS and displays BASIC.SYSTEM");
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
        std::printf("Keyboard probes=%u delivered=%u cleared=%u queue=%zu/%zu\n",
                    test_keyboard_polls, test_keyboard_deliveries,
                    test_keyboard_clears, test_keyboard_position,
                    test_keyboard_queue.size());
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
