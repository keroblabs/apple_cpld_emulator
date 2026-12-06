// CPLD-FW-0003 production cold boot: actual W65C02 core, RTL pins, IOMEM
// service, and pin-driven physical SRAM. No ROM fixture or memory injection.
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

#include "board_service.h"
#include "external_card_fixture.h"
#include "filesys_drv.h"
#include "iomem_controller.h"
#include "keyboard_controller.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "onboard_transport.h"
#include "rom_backing.h"
#include "rom_download_controller.h"
#include "rom_download_stream.h"
#include "rom_firmware.h"
#include "spi_controller.h"
#include "sw_switch.h"
#include "rtl_cpu_65816.h"
#include "rtl_model.h"
#include "test_rom_bank_fixture.h"
#include "test_input_driver.h"

namespace {
struct Record {
    uint32_t physical;
    uint32_t image_offset;
    uint32_t size;
};

static constexpr std::array<Record, 6> kRecords = {{
    {0x71000u, 0x01000u, 0x01000u},
    {0x72000u, 0x02000u, 0x01000u},
    {0x74000u, 0x04000u, 0x04000u},
    {0x78000u, 0x08000u, 0x04000u},
    {0x7C000u, 0x0C000u, 0x01000u},
    {0x7D000u, 0x0D000u, 0x03000u},
}};

static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL production boot: %s\n", message);
    }
}

static bool read_physical(uint32_t address, uint8_t *value)
{
    return memory_controller_inspect_physical(address, value) != FALSE;
}

static bool screen_contains(const char *text)
{
    const bool eighty = mmu_controller_read_sw_switch(SW_80COL) != 0;
    const uint16_t page = mmu_controller_read_sw_switch(SW_PAGE2) ? 0x0800 : 0x0400;
    std::array<char, 81> row{};
    for (unsigned row_index = 0; row_index < 24; ++row_index) {
        const uint16_t base = static_cast<uint16_t>(page +
            ((row_index & 7u) * 0x80u) + ((row_index >> 3u) * 0x28u));
        unsigned column_out = 0;
        for (unsigned column = 0; column < 40; ++column) {
            const uint16_t pair = mmu_controller_read_16(base + column);
            const uint8_t main_char = static_cast<uint8_t>(pair) & 0x7Fu;
            const uint8_t aux_char = static_cast<uint8_t>(pair >> 8) & 0x7Fu;
            row[column_out++] = main_char >= 0x20 && main_char <= 0x7E
                              ? static_cast<char>(main_char) : ' ';
            if (eighty) {
                row[column_out++] = aux_char >= 0x20 && aux_char <= 0x7E
                                  ? static_cast<char>(aux_char) : ' ';
            }
        }
        row[column_out] = '\0';
        if (std::strstr(row.data(), text) != nullptr) return true;
    }
    return false;
}

static bool screen_has_basic_prompt(void)
{
    const bool eighty = mmu_controller_read_sw_switch(SW_80COL) != 0;
    const uint16_t page = mmu_controller_read_sw_switch(SW_PAGE2) ? 0x0800 : 0x0400;
    for (unsigned row_index = 0; row_index < 24; ++row_index) {
        const uint16_t base = static_cast<uint16_t>(page +
            ((row_index & 7u) * 0x80u) + ((row_index >> 3u) * 0x28u));
        for (unsigned column = 0; column < 40; ++column) {
            const uint16_t pair = mmu_controller_read_16(base + column);
            if ((static_cast<uint8_t>(pair) & 0x7Fu) == ']') return true;
            if (eighty && (static_cast<uint8_t>(pair >> 8) & 0x7Fu) == ']') return true;
        }
    }
    return false;
}

static void run_mode(cpld_mode_t mode, const char *name)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    ExternalCardBusFixture desktop_a2vga{};
    const slot_bus_device_t desktop_device = desktop_a2vga.device();
    const slot_bus_device_t *external = mode == CPLD_MODE_DESKTOP
                                     ? &desktop_device : nullptr;
    const uint8_t *image = rom_backing_data();
    std::array<uint8_t, 7> spi_backpressure_ids{};
    bool spi_backpressure_queued = true;
    bool spi_backpressure_released = false;
    std::vector<uint32_t> bank7_writes;
    uint64_t cpu_to_cpu_cycles = 0;
    uint64_t f1_writes = 0;
    uint64_t f2_reads = 0;
    uint64_t c046_writes = 0;
    bool last_f1_write = false;
    bool last_f2_read = false;
    bool last_c046_write = false;
    const uint16_t apple_vector = static_cast<uint16_t>(
        image[0xFFFC] | (static_cast<uint16_t>(image[0xFFFD]) << 8));
    bool reached_apple_vector = false;
    test_input_driver_clear();

    check(image != nullptr, "controller-side ROM image is prepared by XA sources");
    if (image == nullptr) return;

    memory_controller_init();
    rtl_model_reset(&cpld, mode);
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Reset;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    mmu_controller_init();
    check(onboard_transport_startup(&cpld) != FALSE,
          "production controller services start before CPU reset execution");
    if (mode == CPLD_MODE_DESKTOP) {
        for (uint8_t &id : spi_backpressure_ids) {
            if (!spi_controller_data_start(SPI_REGISTER_NONE, 0, &id)) {
                spi_backpressure_queued = false;
                break;
            }
        }
        check(spi_backpressure_queued,
              "desktop cold boot begins with all seven real SPI queue slots occupied");
    }

    uint8_t poison = 0;
    check(read_physical(0x70000u, &poison) && poison == 0xA0u &&
          read_physical(0x7FFFCu, &poison) && poison == 0xA0u,
          "bank 7 starts poisoned; no seed or initialized Apple vector is present");

    constexpr uint64_t kMaximumCycles = 30000000u;
    const auto started = std::chrono::steady_clock::now();
    for (uint64_t cycle = 0; cycle < kMaximumCycles; ++cycle) {
        board_service_cpu_cycle(&cpu, &cpld, external);
        ++cpu_to_cpu_cycles;

        const cpld_model_MMU_t &mmu = cpld.MMU;
        const bool f1_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F1u &&
                              !mmu.cpu_rw;
        const bool f2_read = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F2u &&
                             mmu.cpu_rw;
        const bool c046_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC046u &&
                                !mmu.cpu_rw;
        if (f1_write && !last_f1_write) ++f1_writes;
        if (f2_read && !last_f2_read) ++f2_reads;
        if (c046_write && !last_c046_write) ++c046_writes;
        last_f1_write = f1_write;
        last_f2_read = f2_read;
        last_c046_write = c046_write;

        if (mmu.cpu_bus_valid && !mmu.cpu_rw && !mmu.bus_wr_n &&
            mmu.mem_address >= 0x70000u && mmu.mem_address <= 0x7FFFFu) {
            bank7_writes.push_back(mmu.mem_address);
        }

        if (mode == CPLD_MODE_DESKTOP && spi_backpressure_queued &&
            !spi_backpressure_released && cycle + 1u == 20000u) {
            check(f1_writes == 1u && f2_reads == 0u,
                  "W65C02 waits for the actual IOMEM ACK while SPI queue capacity is exhausted");
            bool all_reaped = true;
            for (uint8_t id : spi_backpressure_ids) {
                spi_data_t response{};
                if (!spi_controller_check_complete(id, &response)) all_reaped = false;
            }
            spi_backpressure_released = true;
            check(all_reaped,
                  "delayed controller queue entries complete before bootstrap data resumes");
        }

        if (c046_writes != 0 && cpu.regs.pc == apple_vector &&
            cpu.exec_state == Exec_State_Fetch) {
            reached_apple_vector = true;
            break;
        }
        if ((cycle + 1u) % 5000000u == 0u) {
            std::printf("%s production boot progress: %llu CPU cycles, %llu bank-7 writes, PC=$%04X\n",
                        name, static_cast<unsigned long long>(cycle + 1u),
                        static_cast<unsigned long long>(bank7_writes.size()),
                        static_cast<unsigned>(cpu.regs.pc));
        }
    }
    const auto elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();

    check(reached_apple_vector,
          "reset vector enters the downloaded Apple system ROM through real handoff");
    check(f1_writes == 1u, "W65C02 issues exactly one BOOT_DOWNLOAD request");
    check(f2_reads == 57367u,
          "W65C02 consumes ACK, envelope, all 57,363 payload bytes and END exactly once");
    check(c046_writes == 1u, "overlay is released once, after complete stream validation");

    uint32_t downloaded_writes = 0;
    bool write_set_valid = true;
    for (uint32_t address : bank7_writes) {
        bool allowed = address >= 0x70000u && address < 0x71000u;
        for (const Record &record : kRecords) {
            if (address >= record.physical && address < record.physical + record.size) {
                allowed = true;
                ++downloaded_writes;
                break;
            }
        }
        write_set_valid = write_set_valid && allowed;
    }
    check(write_set_valid,
          "bank-7 writes stay in reserved bootstrap scratch and the six approved image ranges");
    check(downloaded_writes == ROM_DOWNLOAD_DATA_SIZE,
          "actual pin-level writes cover exactly 57,344 image bytes");

    bool image_matches = true;
    uint32_t mismatches = 0;
    for (const Record &record : kRecords) {
        for (uint32_t offset = 0; offset < record.size; ++offset) {
            uint8_t actual = 0;
            if (!read_physical(record.physical + offset, &actual) ||
                actual != image[record.image_offset + offset]) {
                image_matches = false;
                ++mismatches;
            }
        }
    }
    check(image_matches, "all six physical destination ranges match controller image bytes");
    if (!image_matches) std::printf("%s image mismatches: %u\n", name, mismatches);

    bool slot3_preserved = true;
    for (uint32_t address = 0x73000u; address < 0x74000u; ++address) {
        uint8_t value = 0;
        if (!read_physical(address, &value) || value != 0xA0u) {
            slot3_preserved = false;
            break;
        }
    }
    check(slot3_preserved, "reserved slot 3 remains poisoned and unwritten");

    const uint8_t handoff[] = {0x9C, 0x46, 0xC0, 0x6C, 0xFC, 0xFF};
    bool trampoline_matches = true;
    for (uint32_t i = 0; i < sizeof(handoff); ++i) {
        uint8_t value = 0;
        trampoline_matches = trampoline_matches &&
            read_physical(0x0800u + i, &value) && value == handoff[i];
    }
    check(trampoline_matches, "six-byte MAIN SRAM trampoline is copied after restoring MMU modes");

    bool cold_start_reached = false;
    bool integrated_slot7 = false;
    bool integrated_boot_sector = false;
    bool integrated_prodos = false;
    bool desktop_basic_prompt = false;
    uint64_t application_cycles = 0;
    if (reached_apple_vector) {
        test_input_driver_clear();
        const uint64_t limit = mode == CPLD_MODE_INTEGRATED ? 50000000u : 5000000u;
        uint32_t keyboard_divider = 0;
        for (uint64_t step = 0; step < limit; ++step) {
            board_service_cpu_cycle(&cpu, &cpld, external);
            ++application_cycles;
            if (++keyboard_divider == 5u) {
                keyboard_divider = 0;
                keyboard_controller_process();
            }
            if (mode == CPLD_MODE_INTEGRATED) {
                if (cpu.exec_state == Exec_State_Fetch && cpu.regs.pc == 0xC700)
                    integrated_slot7 = true;
                if (integrated_slot7 && cpu.exec_state == Exec_State_Fetch &&
                    cpu.regs.pc == 0x0801) integrated_boot_sector = true;
                if (integrated_slot7 && integrated_boot_sector &&
                    (step & 0x0FFFu) == 0u &&
                    (screen_contains("ENTER PREFIX") || screen_contains("APPLEWORKS") ||
                     screen_has_basic_prompt())) {
                    integrated_prodos = true;
                    break;
                }
            } else if ((step & 0x7Fu) == 0u && screen_has_basic_prompt()) {
                desktop_basic_prompt = true;
                break;
            }
        }
        cold_start_reached = mode == CPLD_MODE_INTEGRATED
                           ? integrated_slot7 && integrated_boot_sector && integrated_prodos
                           : desktop_basic_prompt;
    }
    check(cold_start_reached,
          mode == CPLD_MODE_INTEGRATED
              ? "downloaded Apple ROM autostarts ProDOS from the real HDD and reaches startup UI"
              : "downloaded Apple ROM reaches the fresh desktop BASIC prompt");

    std::printf("%s cold boot: %s, cycles=%llu, seconds=%.2f, CPU RX=%llu, bank-7 writes=%zu\n",
                name, reached_apple_vector ? "PASS" : "FAIL",
                static_cast<unsigned long long>(cpu_to_cpu_cycles), elapsed,
                static_cast<unsigned long long>(f2_reads), bank7_writes.size());
    std::printf("%s post-vector startup: cycles=%llu, slot7=%u, sector=%u, ProDOS=%u, BASIC prompt=%u\n",
                name, static_cast<unsigned long long>(application_cycles),
                integrated_slot7 ? 1u : 0u, integrated_boot_sector ? 1u : 0u,
                integrated_prodos ? 1u : 0u, desktop_basic_prompt ? 1u : 0u);
}

static uint8_t probe_board_read(cpld_data_t &cpld, uint16_t address)
{
    const bool_t valid = rtl_model_iterate(address, TRUE, 0,
                                           &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    if (valid) mmu_controller_access(address, 0, TRUE);
    (void)memory_controller_access(&cpld, address, 0);
    return board_service_resolve_data_bus(&cpld);
}

static void run_boot_fault_case(const char *name,
                                rom_download_test_fault_t fault,
                                uint16_t payload_offset,
                                bool override_ack,
                                uint8_t ack_value,
                                uint32_t minimum_mailbox_reads)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    bool started;
    uint64_t mailbox_reads = 0;
    uint64_t request_writes = 0;
    uint64_t overlay_release_writes = 0;
    bool last_read = false;
    bool last_request = false;
    bool last_release = false;
    uint32_t settle_cycles = 0;

    test_input_driver_clear();
    memory_controller_init();
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    mmu_controller_init();
    started = onboard_transport_startup(&cpld) != FALSE;
    if (started) {
        rom_download_controller_test_set_fault(fault, payload_offset);
        if (override_ack) iomem_controller_test_override_ack(ack_value);
    }

    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Reset;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;

    check(started, "fault case starts the normal controller, RTL and SRAM model");
    uint8_t physical_vector = 0;
    check(read_physical(0x7FFFCu, &physical_vector) && physical_vector == 0xA0u,
          "fault case begins with a poisoned downloaded reset vector");

    const uint64_t maximum_cycles = fault == ROM_DOWNLOAD_TEST_FAULT_EARLY_END
                                  ? 1000000u : 250000u;
    for (uint64_t cycle = 0; cycle < maximum_cycles && started; ++cycle) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        const cpld_model_MMU_t &mmu = cpld.MMU;
        const bool mailbox_read = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F2u &&
                                  mmu.cpu_rw;
        const bool request_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F1u &&
                                   !mmu.cpu_rw;
        const bool release_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC046u &&
                                   !mmu.cpu_rw;
        if (mailbox_read && !last_read) ++mailbox_reads;
        if (request_write && !last_request) ++request_writes;
        if (release_write && !last_release) ++overlay_release_writes;
        last_read = mailbox_read;
        last_request = request_write;
        last_release = release_write;

        if (mailbox_reads >= minimum_mailbox_reads) {
            if (++settle_cycles >= 128u) break;
        }
    }

    check(request_writes == 1u && mailbox_reads >= minimum_mailbox_reads,
          "real W65C02 receives the injected service fault over the SPI/IOMEM pins");
    check(overlay_release_writes == 0u,
          "invalid or unavailable response never writes C046 to release the overlay");
    check(read_physical(0x7FFFCu, &physical_vector) && physical_vector == 0xA0u,
          "faulted download leaves the Apple reset vector invalid in physical SRAM");
    const uint8_t boot_vector_low = probe_board_read(cpld, 0xFFFCu);
    const uint8_t boot_vector_high = probe_board_read(cpld, 0xFFFDu);
    check(boot_vector_low == 0x00u && boot_vector_high == 0xFFu &&
          cpld.MMU.ram_en_n && !cpld.IOU.data_en_n,
          "synthesized boot ROM still owns the reset vector after the fault");
    std::printf("Production boot fault %s: RX=%llu, C046 writes=%llu\n", name,
                static_cast<unsigned long long>(mailbox_reads),
                static_cast<unsigned long long>(overlay_release_writes));
}

static void run_boot_fault_tests(void)
{
    const unsigned previous_checks = checks;
    const unsigned previous_failures = failures;
    run_boot_fault_case("wrong ACK", ROM_DOWNLOAD_TEST_FAULT_NONE, 0,
                        true, 0x61u, 1u);
    run_boot_fault_case("missing response", ROM_DOWNLOAD_TEST_FAULT_NO_RESPONSE, 0,
                        false, 0, 1u);
    run_boot_fault_case("error status", ROM_DOWNLOAD_TEST_FAULT_STATUS, 0,
                        false, 0, 2u);
    run_boot_fault_case("wrong length", ROM_DOWNLOAD_TEST_FAULT_LENGTH, 0,
                        false, 0, 4u);
    run_boot_fault_case("unknown record", ROM_DOWNLOAD_TEST_FAULT_RECORD, 0,
                        false, 0, 5u);
    run_boot_fault_case("invalid page count", ROM_DOWNLOAD_TEST_FAULT_PAGE_COUNT, 0,
                        false, 0, 7u);
    run_boot_fault_case("early END", ROM_DOWNLOAD_TEST_FAULT_EARLY_END, 4099u,
                        false, 0, 4104u);
    run_boot_fault_case("truncated stream", ROM_DOWNLOAD_TEST_FAULT_TRUNCATE, 128u,
                        false, 0, 132u);
    std::printf("Production boot failure handling: %u checks, %u failures\n",
                checks - previous_checks, failures - previous_failures);
}

static bool reset_production_cpu(cpld_data_t &cpld, rtl_access_t &cpu,
                                 cpld_mode_t mode, bool clear_sram)
{
    if (clear_sram) memory_controller_init();
    rtl_model_reset(&cpld, mode);
    mmu_controller_init();
    if (!onboard_transport_startup(&cpld)) return false;

    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Reset;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    return true;
}

static void run_reset_recovery_case(const char *name, uint64_t request_target,
                                   uint64_t mailbox_target)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    const uint8_t *image = rom_backing_data();
    uint8_t physical_vector = 0;
    uint64_t first_reads = 0;
    uint64_t first_requests = 0;
    uint64_t first_releases = 0;
    uint64_t second_reads = 0;
    uint64_t second_requests = 0;
    uint64_t second_releases = 0;
    uint64_t first_cycles = 0;
    uint64_t second_cycles = 0;
    bool first_last_read = false;
    bool first_last_request = false;
    bool first_last_release = false;
    bool second_last_read = false;
    bool second_last_request = false;
    bool second_last_release = false;
    bool reset_point_reached = false;
    bool recovered_to_apple = false;

    test_input_driver_clear();
    const bool started = reset_production_cpu(cpld, cpu, CPLD_MODE_INTEGRATED, true);
    check(started, "coordinated reset test starts the normal integrated board service");
    if (!started || image == nullptr) return;

    for (; first_cycles < 30000000u; ++first_cycles) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        const cpld_model_MMU_t &mmu = cpld.MMU;
        const bool read = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F2u && mmu.cpu_rw;
        const bool request = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F1u && !mmu.cpu_rw;
        const bool release = mmu.cpu_bus_valid && mmu.cpu_address == 0xC046u && !mmu.cpu_rw;
        if (read && !first_last_read) ++first_reads;
        if (request && !first_last_request) ++first_requests;
        if (release && !first_last_release) ++first_releases;
        first_last_read = read;
        first_last_request = request;
        first_last_release = release;

        const bool request_phase = request_target != 0 && first_requests >= request_target &&
                                   first_reads == mailbox_target;
        const bool mailbox_phase = request_target == 0 && first_reads >= mailbox_target;
        if (request_phase || mailbox_phase) {
            reset_point_reached = true;
            break;
        }
    }

    check(reset_point_reached, "reset is asserted at the requested live firmware phase");
    check(first_releases == 0,
          "the boot overlay remains active before each coordinated mid-download reset");
    const uint8_t vector_before_reset = read_physical(0x7FFFCu, &physical_vector)
                                      ? physical_vector : 0;
    check((mailbox_target == 57367u)
              ? vector_before_reset == image[0xFFFC]
              : vector_before_reset == 0xA0u,
          "reset point has either the expected partial or complete physical vector state");

    const bool restarted = reset_production_cpu(cpld, cpu, CPLD_MODE_INTEGRATED, false);
    check(restarted, "hardware reset reinitializes the CPU, RTL mailbox and controller");
    if (!restarted) return;
    check(probe_board_read(cpld, 0xFFFCu) == 0x00u &&
          probe_board_read(cpld, 0xFFFDu) == 0xFFu &&
          cpld.MMU.ram_en_n && !cpld.IOU.data_en_n,
          "hardware reset re-enables the synthesized boot overlay over retained SRAM");

    const uint16_t apple_vector = static_cast<uint16_t>(
        image[0xFFFC] | (static_cast<uint16_t>(image[0xFFFD]) << 8));
    for (; second_cycles < 30000000u; ++second_cycles) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        const cpld_model_MMU_t &mmu = cpld.MMU;
        const bool read = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F2u && mmu.cpu_rw;
        const bool request = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F1u && !mmu.cpu_rw;
        const bool release = mmu.cpu_bus_valid && mmu.cpu_address == 0xC046u && !mmu.cpu_rw;
        if (read && !second_last_read) ++second_reads;
        if (request && !second_last_request) ++second_requests;
        if (release && !second_last_release) ++second_releases;
        second_last_read = read;
        second_last_request = request;
        second_last_release = release;
        if (second_releases == 1u && cpu.exec_state == Exec_State_Fetch &&
            cpu.regs.pc == apple_vector) {
            recovered_to_apple = true;
            break;
        }
    }

    check(second_requests == 1u && second_reads == 57367u && second_releases == 1u,
          "restarted firmware consumes one complete fresh stream before releasing C046");
    check(recovered_to_apple,
          "repeated cold boot from retained partial SRAM reaches the downloaded Apple vector");
    check(read_physical(0x7FFFCu, &physical_vector) &&
          physical_vector == image[0xFFFC],
          "recovered reset vector is the downloaded Apple image byte");
    std::printf("Production reset recovery %s: first RX=%llu, recovery RX=%llu, cycles=%llu/%llu\n",
                name, static_cast<unsigned long long>(first_reads),
                static_cast<unsigned long long>(second_reads),
                static_cast<unsigned long long>(first_cycles),
                static_cast<unsigned long long>(second_cycles));
}

static void run_boot_reset_tests(void)
{
    const unsigned previous_checks = checks;
    const unsigned previous_failures = failures;
    run_reset_recovery_case("command", 1u, 0u);
    run_reset_recovery_case("response header", 0u, 2u);
    run_reset_recovery_case("payload", 0u, 20u);
    run_reset_recovery_case("pre-handoff", 0u, 57367u);
    std::printf("Production boot reset recovery: %u checks, %u failures\n",
                checks - previous_checks, failures - previous_failures);
}
}

int run_production_rom_boot_tests(const char *image_root)
{
    checks = 0;
    failures = 0;
    check(filesys_drv_test_set_root(image_root) != FALSE,
          "test image root selects the normal production XA source inputs");
    check(rom_firmware_init() != FALSE,
          "normal production XA firmware and canonical Apple ROM sources prepare");
    if (rom_backing_data() == nullptr) {
        std::printf("Production boot: no prepared controller image\n");
        return 1;
    }

    const char *requested_mode = std::getenv("ROM_BOOT_MODE");
    if (requested_mode == nullptr || std::strcmp(requested_mode, "integrated") == 0) {
        run_mode(CPLD_MODE_INTEGRATED, "integrated");
        run_boot_fault_tests();
        run_boot_reset_tests();
    }
    if (requested_mode == nullptr || std::strcmp(requested_mode, "desktop") == 0)
        run_mode(CPLD_MODE_DESKTOP, "desktop");
    if (requested_mode != nullptr && std::strcmp(requested_mode, "integrated") != 0 &&
        std::strcmp(requested_mode, "desktop") != 0) {
        check(false, "ROM_BOOT_MODE is integrated or desktop");
    }
    std::printf("Production W65C02 boot: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
