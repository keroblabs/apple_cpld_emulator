// CPLD-ROM-0001/0003. Drive the combined IOU/MMU and the same scheduler,
// soft switches and memory controller used by the board.
#include <fstream>
#include <array>
#include <utility>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "apple2rom.h"
#include "memory_controller.h"
#include "rom_backing.h"
#include "mmu_controller.h"
#include "sw_switch.h"
#include "board_service.h"
extern "C" {
#include "embedded.h"
}
#ifdef swap
#undef swap
#endif
#include "rtl_model.h"
#include "rtl_interface.h"
#include "Vcpld_top___024root.h"
#include "test_rom_bank_fixture.h"

static unsigned checks;
static unsigned failures;

static bool expect_memory_abort(cpld_data_t cpld, uint32_t address, uint8_t data)
{
    const pid_t child = fork();
    if (child == 0) {
        const struct rlimit no_core = {0, 0};
        (void)setrlimit(RLIMIT_CORE, &no_core);
        (void)memory_controller_access(&cpld, address, data);
        _exit(0);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child &&
           WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

int run_iomem_hdd_tests(cpld_data_t *cpld, const char *fixture_root);
int run_rom_download_stream_host_tests(const char *image_root);
int run_iomem_rom_download_tests(const char *image_root);
int run_slot7_firmware_tests(const char *fixture_root, const char *original_image);
int run_desktop_cpu_test(const char *scenario);
int run_peripheral_pin_tests(cpld_mode_t mode);
int run_external_peripheral_tests();
int run_em0001_timing_tests(const char *trace_path);
int run_em0001_production_completion_probe(const char *target);

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        printf("FAIL: %s\n", message);
    }
}

static bool completed_sram_write(const cpld_model_MMU_t &mmu)
{
    return mmu.cpu_bus_valid && !mmu.cpu_rw && mmu.cpu_write_cycle_valid &&
           mmu.cpu_write_data_valid && mmu.cpu_write_terminated &&
           mmu.cpu_write_sram_committed && !mmu.cpu_write_ram_en_n &&
           mmu.cpu_write_bus_rd_n && !mmu.cpu_write_bus_wr_n;
}

static bool_t observe_completed_cpu_cycle(cpld_data_t &cpld, uint16_t addr,
                                          bool read, uint8_t byte)
{
    const bool_t raw_bus_valid = rtl_model_iterate(addr, read, byte,
                                                   &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    if (raw_bus_valid) {
        mmu_controller_access(addr, byte, read);
    }
    return raw_bus_valid;
}

static uint8_t access(cpld_data_t &cpld, uint16_t addr, bool read = true, uint8_t byte = 0)
{
    (void)observe_completed_cpu_cycle(cpld, addr, read, byte);
    (void)memory_controller_access(&cpld, addr, byte);
    return board_service_resolve_data_bus(&cpld);
}

static bool wait_generated_phase(cpld_data_t &cpld, bool high)
{
    for (unsigned cycle = 0; cycle < 14; ++cycle) {
        if (static_cast<bool>(rtl_model_observe_phi0(p_model)) == high) return true;
        rtl_model_step_oscillator(&cpld.MMU, &cpld.IOU);
    }
    return static_cast<bool>(rtl_model_observe_phi0(p_model)) == high;
}

static bool wait_generated_ph3(cpld_data_t &cpld, bool high)
{
    for (unsigned cycle = 0; cycle < 14; ++cycle) {
        if (static_cast<bool>(rtl_model_observe_ph3(p_model)) == high) return true;
        rtl_model_step_oscillator(&cpld.MMU, &cpld.IOU);
    }
    return static_cast<bool>(rtl_model_observe_ph3(p_model)) == high;
}

static uint8_t iomem_write_data_register()
{
    return static_cast<uint8_t>(p_model->rootp->cpld_top__DOT__iomem_instance__DOT__reg_out_r);
}

static void trace_hw0016_timing(std::ofstream &trace, const char *case_name,
                                unsigned edge, const char *event)
{
    if (!trace) return;
    trace << case_name << ',' << edge << ',' << event << ','
          << static_cast<unsigned>(p_model->CLK_14M) << ','
          << static_cast<unsigned>(rtl_model_observe_phi0(p_model)) << ','
          << static_cast<unsigned>(p_model->PHI2_O) << ','
          << static_cast<unsigned>(rtl_model_observe_ph3(p_model)) << ','
          << std::hex << static_cast<unsigned>(p_model->ADDR) << ','
          << static_cast<unsigned>(p_model->CPU_RW) << ','
          << static_cast<unsigned>(p_model->DATA) << ','
          << static_cast<unsigned>(p_model->DATA__out) << ','
          << static_cast<unsigned>(p_model->DATA__en) << ','
          << static_cast<unsigned>(p_model->DATA_EN_N) << ','
          << static_cast<unsigned>(p_model->RAM_EN_N) << ','
          << static_cast<unsigned>(p_model->BUS_RD_N) << ','
          << static_cast<unsigned>(p_model->BUS_WR_N) << ','
          << static_cast<unsigned>(p_model->MEM_ADDR_OUT) << ','
          << std::dec << iomem_write_data_register() << '\n';
}

static int run_hw0016_timing_tests()
{
    checks = 0;
    failures = 0;
    cpld_data_t cpld{};
    cpld.mode = CPLD_MODE_INTEGRATED;
    std::ofstream trace;
    if (const char *path = std::getenv("HW0016_TIMING_TRACE")) {
        trace.open(path);
        check(static_cast<bool>(trace), "open HW-0016 timing CSV trace");
        if (trace) {
            trace << "case,master_edge,event,clk_14m,phi0,phi2_o,ph3,address,cpu_rw,"
                     "data_pin,cpld_data_out,cpld_data_oe,data_en_n,ram_en_n,bus_rd_n,"
                     "bus_wr_n,mem_addr_out,iomem_write_data\n";
        }
    }

    auto reset = [&]() {
        rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
        const bool low_phase = wait_generated_phase(cpld, false) &&
                               wait_generated_ph3(cpld, false);
        return low_phase && !p_model->PHI2_O && !rtl_model_observe_ph3(p_model);
    };
    auto step = [&](const char *case_name, unsigned &edge, const char *event) {
        rtl_model_step_oscillator(&cpld.MMU, &cpld.IOU);
        ++edge;
        trace_hw0016_timing(trace, case_name, edge, event);
    };

    // SRAM reads start only after PH3 rises, stay enabled through the
    // post-PHI2 tail, and release when PH3 falls.
    check(reset(), "SRAM read starts with both CPU phases low");
    p_model->ADDR = 0x0200;
    p_model->CPU_RW = TRUE;
    p_model->eval();
    unsigned edge = 0;
    trace_hw0016_timing(trace, "sram_read", edge, "setup");
    unsigned wait = 0;
    while (!p_model->PHI2_O && wait++ < 14) step("sram_read", edge, "master_rise");
    check(p_model->PHI2_O && !rtl_model_observe_ph3(p_model) &&
          p_model->BUS_RD_N && p_model->BUS_WR_N,
          "SRAM read strobe waits for PH3 after PHI2_O rises");
    step("sram_read", edge, "ph3_rise");
    check(rtl_model_observe_ph3(p_model) && !p_model->BUS_RD_N &&
          !p_model->RAM_EN_N && p_model->BUS_WR_N,
          "selected SRAM read asserts BUS_RD_N in PH3");
    while (p_model->PHI2_O && wait++ < 28) step("sram_read", edge, "master_rise");
    check(!p_model->PHI2_O && rtl_model_observe_ph3(p_model) &&
          !p_model->BUS_RD_N && p_model->BUS_WR_N,
          "SRAM read ownership continues after PHI2_O falls");
    step("sram_read", edge, "ph3_fall");
    check(!rtl_model_observe_ph3(p_model) && p_model->BUS_RD_N && p_model->BUS_WR_N,
          "SRAM read strobes end when PH3 falls");

    // Writes use the undelayed high phase and never continue in the PH3 tail.
    check(reset(), "SRAM write starts with both CPU phases low");
    p_model->ADDR = 0x0200;
    p_model->CPU_RW = FALSE;
    p_model->DATA = 0xA5;
    p_model->eval();
    edge = 0;
    wait = 0;
    trace_hw0016_timing(trace, "sram_write", edge, "setup");
    while (!p_model->PHI2_O && wait++ < 14) step("sram_write", edge, "master_rise");
    check(p_model->PHI2_O && !p_model->BUS_WR_N && p_model->BUS_RD_N &&
          p_model->DATA__en == 0,
          "SRAM write asserts WE only during PHI2 and keeps CPLD DATA high impedance");
    while (p_model->PHI2_O && wait++ < 28) step("sram_write", edge, "master_rise");
    check(!p_model->PHI2_O && rtl_model_observe_ph3(p_model) && p_model->BUS_WR_N,
          "SRAM write terminates at PHI2_O fall and is not extended by PH3");
    step("sram_write", edge, "ph3_fall");
    check(p_model->BUS_WR_N && p_model->BUS_RD_N,
          "SRAM strobes remain inactive after PH3 falls");

    // Stage 0 is an actual CPLD data driver; logical DATA_EN_N may be active
    // before the physical PH3-qualified pin enables the output.
    check(reset(), "Stage 0 read starts with both CPU phases low");
    p_model->ADDR = 0xFFC0;
    p_model->CPU_RW = TRUE;
    p_model->eval();
    edge = 0;
    wait = 0;
    trace_hw0016_timing(trace, "stage0_read", edge, "setup");
    while (!p_model->PHI2_O && wait++ < 14) step("stage0_read", edge, "master_rise");
    check(p_model->PHI2_O && !rtl_model_observe_ph3(p_model) &&
          !p_model->DATA_EN_N && p_model->DATA__en == 0,
          "Stage 0 logical select does not enable the physical DATA driver before PH3");
    step("stage0_read", edge, "ph3_rise");
    check(rtl_model_observe_ph3(p_model) && p_model->DATA__en == 0xFF,
          "Stage 0 ROM physically drives DATA after PH3 rises");
    while (p_model->PHI2_O && wait++ < 28) step("stage0_read", edge, "master_rise");
    check(!p_model->PHI2_O && rtl_model_observe_ph3(p_model) && p_model->DATA__en == 0xFF,
          "Stage 0 ROM keeps its physical read driver through the PH3 tail");
    step("stage0_read", edge, "ph3_fall");
    check(p_model->DATA__en == 0,
          "Stage 0 ROM physical DATA driver releases at PH3 fall");

    // Publish a new CPU write byte after the +T master rising edge. IOMEM
    // must keep the old payload through that edge and capture only at +2T.
    for (uint8_t published : {static_cast<uint8_t>(0x00), static_cast<uint8_t>(0xFF)}) {
        check(reset(), "IOMEM write starts with both CPU phases low");
        const char *case_name = published == 0 ? "iomem_write_00" : "iomem_write_ff";
        const uint8_t poison = static_cast<uint8_t>(~published);
        p_model->ADDR = 0xC0F1;
        p_model->CPU_RW = FALSE;
        p_model->DATA = poison;
        p_model->eval();
        edge = 0;
        wait = 0;
        trace_hw0016_timing(trace, case_name, edge, "setup_poison");
        while (!p_model->PHI2_O && wait++ < 14) step(case_name, edge, "master_rise");
        check(p_model->PHI2_O && iomem_write_data_register() == 0,
              "IOMEM does not capture CPU write data at PHI2_O rise");
        step(case_name, edge, "plus_1T");
        check(iomem_write_data_register() == 0,
              "IOMEM payload remains unchanged at the +T publication boundary");
        p_model->DATA = published;
        p_model->eval();
        check(iomem_write_data_register() == 0,
              "settling newly published CPU DATA does not invent a capture edge");
        trace_hw0016_timing(trace, case_name, edge, "publish_after_plus_1T");
        step(case_name, edge, "plus_2T_capture");
        check(iomem_write_data_register() == published,
              "IOMEM captures valid 00/FF CPU write data at +2T");
        while (p_model->PHI2_O && wait++ < 28) step(case_name, edge, "master_rise");
        check(!p_model->PHI2_O && p_model->BUS_WR_N &&
              iomem_write_data_register() == published,
              "IOMEM retains the captured byte through write termination");
    }

    std::printf("HW-0016 directed timing: %u checks, %u failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}

static uint16_t spi_exchange(cpld_data_t &cpld, uint8_t selector, uint8_t payload,
                             bool interleave_mailbox_reads = false)
{
    cpld_model_t context = {&cpld.MMU, &cpld.IOU, p_model};
    spi_slave_send_data(&context, selector, payload);

    for (unsigned cycle = 0; cycle < 64 && !spi_slave_is_done(&context); ++cycle) {
        // Each dummy or mailbox access advances the generated CPU clock and
        // oscillator-timed SPI master through their normal shared scheduler.
        const uint16_t address = interleave_mailbox_reads && cycle % 3 == 1
                               ? 0xC0F3 : 0x0200;
        access(cpld, address);
    }

    check(spi_slave_is_done(&context), "13-bit SPI transfer completes under concurrent PHI_0");
    const uint16_t response = spi_slave_get_received_data(&context);
    // Allow the two falling-edge CPU-domain synchronizer stages to settle.
    // This is a test observation delay, not an emulator-side mailbox update.
    access(cpld, 0x0200);
    access(cpld, 0x0200);
    return response;
}

static void test_mmu_peripheral_outputs(cpld_data_t &cpld)
{
    check(p_model->CAS_OUT && p_model->SPK_OUT,
          "MMU cassette and speaker outputs start in their reset state");

    access(cpld, 0xC020);
    check(!p_model->CAS_OUT, "Apple $C020 toggles the MMU cassette output low");
    access(cpld, 0x0200);
    check(!cpld.IOU.casout && cpld.IOU.casout == p_model->CAS_OUT,
          "emulator captures the MMU cassette output");
    access(cpld, 0xC020);
    check(p_model->CAS_OUT, "a second Apple $C020 access toggles cassette high");
    access(cpld, 0x0200);
    check(cpld.IOU.casout && cpld.IOU.casout == p_model->CAS_OUT,
          "emulator captures the updated cassette output");

    access(cpld, 0xC030);
    check(!p_model->SPK_OUT, "Apple $C030 toggles the MMU speaker output low");
    access(cpld, 0x0200);
    check(!cpld.IOU.spk && cpld.IOU.spk == p_model->SPK_OUT,
          "emulator captures the MMU speaker output");
    access(cpld, 0xC030);
    check(p_model->SPK_OUT, "a second Apple $C030 access toggles speaker high");
    access(cpld, 0x0200);
    check(cpld.IOU.spk && cpld.IOU.spk == p_model->SPK_OUT,
          "emulator captures the updated speaker output");

    const uint16_t annunciator_addresses[] = {
        0xC058, 0xC059, 0xC05A, 0xC05B,
        0xC05C, 0xC05D, 0xC05E, 0xC05F
    };
    const uint8_t *annunciator_outputs[] = {
        &p_model->AN0, &p_model->AN0,
        &p_model->AN1, &p_model->AN1,
        &p_model->AN2, &p_model->AN2,
        &p_model->AN3, &p_model->AN3
    };
    for (unsigned i = 0; i < sizeof(annunciator_addresses) / sizeof(annunciator_addresses[0]); ++i) {
        const bool set = annunciator_addresses[i] & 1;
        access(cpld, annunciator_addresses[i], false);
        check(*annunciator_outputs[i] == set,
              set ? "Apple annunciator set address drives the MMU output high"
                  : "Apple annunciator clear address drives the MMU output low");
    }
}

static void expect_iou_read(cpld_data_t &cpld, uint16_t address, uint8_t expected)
{
    const uint8_t board_data = access(cpld, address);
    const bool memory_idle = cpld.MMU.ram_en_n &&
                             cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n;
    ++checks;
    if (board_data != expected || cpld.IOU.data_bus != expected ||
        cpld.IOU.data_en_n || !memory_idle) {
        ++failures;
        std::printf("FAIL $%04X IOU read expected=$%02X RTL=$%02X CPU=$%02X DATA_EN_N=%u memory_idle=%u\n",
                    address, expected, cpld.IOU.data_bus, board_data, cpld.IOU.data_en_n, memory_idle);
    }
}

static void test_spi_mailbox(cpld_data_t &cpld)
{
    access(cpld, 0xC0F1, false, 0xB6);
    access(cpld, 0xC0F1, false, 0xFF); // Must not overwrite B6.
    cpld.IOU.data_bus = 0xFF;
    check(!cpld.IOU.data_en_n && memory_controller_access(&cpld, 0xC0F1, 0xB6) == 0,
          "IOU select on a mailbox write does not return stale IOU data");
    expect_iou_read(cpld, 0xC0F1, 0x80); // Apple-write pending.
    const uint16_t apple_byte = spi_exchange(cpld, 0, 0);
    check((apple_byte & 0xFF) == 0xB6 && ((apple_byte >> 8) & 0x07) == 1,
          "SPI selector 0 consumes the Apple byte and returns its pending flag");
    expect_iou_read(cpld, 0xC0F1, 0); // Selector 0 clears Apple-write pending.

    spi_exchange(cpld, 1, 0x69);
    spi_exchange(cpld, 1, 0xFF); // Must not overwrite 69.
    expect_iou_read(cpld, 0xC0F3, 0x80); // Selector 1 sets Apple-read pending.
    expect_iou_read(cpld, 0xC0F2, 0x69); // Consume the reply byte.
    expect_iou_read(cpld, 0xC0F3, 0); // Reading the reply clears Apple-read pending.
}

static void test_oscillator_scheduler(cpld_data_t &cpld)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    check(cpld.MMU.oscillator_cycle_counter == 56 &&
          !rtl_model_observe_phi0(p_model),
          "HW-0014 reset advances four generated PHI_0 periods and releases low");

    // RESET does not stop the physical oscillator or generated CPU clock.
    p_model->RESET = FALSE;
    p_model->eval();
    bool previous_phase = rtl_model_observe_phi0(p_model);
    unsigned reset_edges = 0;
    uint64_t before_oscillator = cpld.MMU.oscillator_cycle_counter;
    for (unsigned cycle = 0; cycle < 28; ++cycle) {
        rtl_model_step_oscillator(&cpld.MMU, &cpld.IOU);
        const bool phase = rtl_model_observe_phi0(p_model);
        if (phase != previous_phase) ++reset_edges;
        previous_phase = phase;
    }
    check(reset_edges == 4 && cpld.MMU.oscillator_cycle_counter - before_oscillator == 28,
          "HW-0014 CLK_14M continues to toggle PHI_0 through asserted RESET");
    p_model->RESET = TRUE;
    p_model->eval();

    // DMA suppresses the physical CPU clock but not the divider. A denied
    // request must not consume a bus cycle or invent an edge on grant changes.
    p_model->DMA_N = FALSE;
    p_model->eval();
    previous_phase = rtl_model_observe_phi0(p_model);
    unsigned dma_edges = 0;
    before_oscillator = cpld.MMU.oscillator_cycle_counter;
    for (unsigned cycle = 0; cycle < 28; ++cycle) {
        rtl_model_step_oscillator(&cpld.MMU, &cpld.IOU);
        const bool phase = rtl_model_observe_phi0(p_model);
        if (phase != previous_phase) ++dma_edges;
        previous_phase = phase;
        check(p_model->PHI2_O == 0,
              "HW-0016 DMA suppresses PHI2_O while internal PHI_0 progresses");
    }
    const uint64_t denied_bus_cycles = cpld.MMU.clock_counter;
    const uint64_t denied_oscillator = cpld.MMU.oscillator_cycle_counter;
    const bool denied_cycle = rtl_model_iterate(0xC030, TRUE, 0,
                                                &cpld.MMU, &cpld.IOU);
    check(dma_edges == 4 && denied_cycle == FALSE &&
          cpld.MMU.clock_counter == denied_bus_cycles &&
          cpld.MMU.oscillator_cycle_counter == denied_oscillator &&
          denied_oscillator - before_oscillator == 28,
          "HW-0014 DMA denial does not acknowledge a CPU cycle or stop oscillator time");
    p_model->DMA_N = TRUE;
    p_model->eval();

    // From a settled low phase, one CPU request consumes one /14 period.
    // The scheduler completes at the falling CLK_14M edge after PHI2_O falls,
    // while PH3 still owns the physical read bus.
    uint64_t before_bus = cpld.MMU.clock_counter;
    before_oscillator = cpld.MMU.oscillator_cycle_counter;
    const bool first_bus = rtl_model_iterate(0xC030, TRUE, 0,
                                             &cpld.MMU, &cpld.IOU);
    check(first_bus && cpld.MMU.clock_counter - before_bus == 1 &&
          cpld.MMU.oscillator_cycle_counter - before_oscillator == 14 &&
          cpld.MMU.cpu_bus_valid && !cpld.MMU.phi_0 && cpld.MMU.phi_3 &&
          p_model->PHI2_O == 0 &&
          cpld.MMU.last_bus_sample_edge == cpld.MMU.last_phi2_fall_edge + 1 &&
          cpld.MMU.last_data_capture_edge == cpld.MMU.last_bus_sample_edge,
          "EM-0001 completes and captures current CPU bus pins at the post-PHI2 master-falling sample");

    // C030 is a falling-edge toggle. A completed bus access changes it once;
    // a second access returns to the original state.
    const bool speaker_before = p_model->SPK_OUT;
    before_bus = cpld.MMU.clock_counter;
    before_oscillator = cpld.MMU.oscillator_cycle_counter;
    const bool second_bus = rtl_model_iterate(0xC030, TRUE, 0,
                                              &cpld.MMU, &cpld.IOU);
    const bool speaker_once = p_model->SPK_OUT;
    const bool second_edge_count = cpld.MMU.clock_counter - before_bus == 1 &&
                                   cpld.MMU.oscillator_cycle_counter - before_oscillator == 14;
    const bool third_bus = rtl_model_iterate(0xC030, TRUE, 0,
                                             &cpld.MMU, &cpld.IOU);
    check(second_bus && third_bus && speaker_once != speaker_before &&
          p_model->SPK_OUT == speaker_before && second_edge_count &&
          cpld.MMU.cpu_bus_valid && !cpld.MMU.phi_0 && p_model->PHI2_O == 0,
          "falling-edge soft-switch effects occur once before post-PHI2 CPU completion");

    // A complete SPI frame consumes oscillator time alongside CPU cycles,
    // and the final data bit is visible at the post-PHI2 PH3-active sample.
    before_bus = cpld.MMU.clock_counter;
    before_oscillator = cpld.MMU.oscillator_cycle_counter;
    (void)spi_exchange(cpld, 1, 0x5A);
    const uint64_t frame_bus_cycles = cpld.MMU.clock_counter - before_bus;
    const uint64_t frame_oscillator_cycles =
        cpld.MMU.oscillator_cycle_counter - before_oscillator;
    const bool reply_valid = rtl_model_iterate(0xC0F2, TRUE, 0,
                                               &cpld.MMU, &cpld.IOU);
    check(frame_bus_cycles > 0 && frame_oscillator_cycles == frame_bus_cycles * 14 &&
          reply_valid && !cpld.MMU.phi_0 && cpld.MMU.cpld_driver_valid &&
          cpld.MMU.cpld_driver_data == 0x5A && cpld.MMU.phi_3 && p_model->PHI2_O == 0,
          "concurrent SPI transfer preserves frame data through the PH3-active post-PHI2 sample");

    std::printf("HW-0014 generated oscillator and scheduler: %u checks, %u failures; ",
                checks - checks_before, failures - failures_before);
    std::printf("one PHI2_O bus cycle=14 oscillator rises; SPI frame=%llu oscillator rises\n",
                static_cast<unsigned long long>(frame_oscillator_cycles));
}

static void test_physical_data_bus_ownership(void)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    cpld_data_t cpld{};
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    memory_controller_init();

    (void)spi_exchange(cpld, 1, 0x00);
    (void)access(cpld, 0xC0F2);
    check(cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0xFF &&
          cpld.MMU.cpld_driver_data == 0x00 && !cpld.IOU.data_en_n,
          "B01 selected IOU read observes a real full-width zero-byte CPLD driver");

    (void)spi_exchange(cpld, 1, 0xFF);
    (void)access(cpld, 0xC0F2);
    check(cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0xFF &&
          cpld.MMU.cpld_driver_data == 0xFF,
          "B01 selected IOU read observes a real full-width FF-byte CPLD driver");

    (void)access(cpld, 0xC0F1, false, 0xA6);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0 &&
          !cpld.IOU.data_en_n,
          "B01 IOU write keeps DATA_EN_N active while the CPLD output is high-Z");
    (void)access(cpld, 0xC0F2);
    check(cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0xFF,
          "B04 back-to-back IOU write-to-read transfers ownership without stale OE");
    (void)access(cpld, 0xC073, false, 0x05);
    check(!cpld.MMU.cpld_driver_valid && cpld.IOU.data_en_n,
          "B01 C073 write reaches the input path with the CPLD output high-Z");

    (void)access(cpld, 0x0200, false, 0xA5);
    (void)access(cpld, 0x0200);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 SRAM read uses the physical memory driver, not the CPLD");
    (void)access(cpld, 0x0201);
    const bool ram_read_owned = cpld.MMU.ram_driver_valid &&
                                cpld.MMU.ram_driver_data == 0xA0 &&
                                !cpld.MMU.cpld_driver_valid;
    (void)access(cpld, 0x0201, false, 0x3C);
    const bool cpu_write_owned = cpld.MMU.cpu_write_data_valid &&
                                 cpld.MMU.cpu_write_data == 0x3C &&
                                 cpld.MMU.cpu_write_terminated &&
                                 cpld.MMU.cpu_write_sram_committed &&
                                 !cpld.MMU.cpu_driver_valid &&
                                 cpld.MMU.cpu_write_bus_rd_n &&
                                 !cpld.MMU.cpu_write_bus_wr_n &&
                                 !cpld.MMU.cpld_driver_valid;
    const uint8_t ram_readback = access(cpld, 0x0201);
    check(ram_read_owned && cpu_write_owned && ram_readback == 0x3C &&
          cpld.MMU.ram_driver_valid && !cpld.MMU.cpld_driver_valid,
          "B04 back-to-back SRAM read-to-CPU-write-to-SRAM-read ownership and data");
    (void)access(cpld, 0xD000);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 SRAM-backed ROM read leaves the CPLD output high-Z");
    const bool first_rom_driver = cpld.MMU.ram_driver_valid &&
                                  !cpld.MMU.cpld_driver_valid &&
                                  cpld.MMU.mem_address == 0x7D000;
    (void)access(cpld, 0xC0F2);
    const bool middle_iou_driver = cpld.MMU.cpld_driver_valid &&
                                  cpld.MMU.cpld_driver_enable == 0xFF &&
                                  !cpld.MMU.ram_driver_valid;
    (void)access(cpld, 0xD000);
    check(first_rom_driver && middle_iou_driver && cpld.MMU.ram_driver_valid &&
          cpld.MMU.mem_address == 0x7D000 && !cpld.MMU.cpld_driver_valid &&
          cpld.MMU.cpld_driver_enable == 0,
          "B04 back-to-back SRAM-ROM-to-IOU-to-SRAM-ROM reads transfer exclusive DATA ownership");

    rtl_model_reset(&cpld, CPLD_MODE_DESKTOP);
    (void)access(cpld, 0xC400);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 selected external slot ROM leaves the CPLD output high-Z");
    (void)access(cpld, 0xC800);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 unowned IOSTB read leaves the CPLD output high-Z");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    p_model->RESET = FALSE;
    (void)access(cpld, 0xC0F2);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 reset-denied IOU read leaves the CPLD output high-Z");
    p_model->RESET = TRUE;
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC0F2);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 DMA-denied IOU read leaves the CPLD output high-Z");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    (void)spi_exchange(cpld, 1, 0xFF);
    rtl_model_t *rtl = p_model;
    rtl->RESET = TRUE;
    rtl->DMA_N = TRUE;
    rtl->ADDR = 0xC0F2;
    rtl->CPU_RW = TRUE;
    rtl->DATA = 0;
    const bool low_phase = wait_generated_phase(cpld, false) &&
                           wait_generated_ph3(cpld, false);
    rtl->eval();
    const bool low_z = rtl->DATA__en == 0;
    const bool high_phase = wait_generated_phase(cpld, true) &&
                            wait_generated_ph3(cpld, true);
    const bool high_drive = rtl->DATA__en == 0xFF && rtl->DATA__out == 0xFF;
    const bool falling_phase = wait_generated_phase(cpld, false) &&
                               wait_generated_ph3(cpld, false);
    rtl->eval();
    const bool release_z = rtl->DATA__en == 0;
    check(low_phase && high_phase && falling_phase && low_z && high_drive && release_z,
          "B01/B04 IOU OE changes Z-to-drive-to-Z at settled low, high and turnaround phases");

    std::printf("B01/B04 raw physical DATA ownership: %u checks, %u failures\n",
                checks - checks_before, failures - failures_before);
}

static void test_denied_core_side_effects(void)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    cpld_data_t cpld{};

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    memory_controller_init();
    (void)access(cpld, 0xC003, false);
    check((access(cpld, 0xC013) & 0x80) != 0,
          "B05 valid RAMRD switch is visible before denial checks");
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC002, false);
    p_model->DMA_N = TRUE;
    check((access(cpld, 0xC013) & 0x80) != 0,
          "B05 DMA-denied C00x write cannot change the RAMRD soft switch");

    (void)access(cpld, 0xC007, false);
    (void)access(cpld, 0xC00B, false);
    check((access(cpld, 0xC015) & 0x80) != 0 &&
          (access(cpld, 0xC017) & 0x80) != 0,
          "B05 INTCXROM and SLOTC3ROM switches are set before denial checks");
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC006, false);
    (void)access(cpld, 0xC00A, false);
    p_model->DMA_N = TRUE;
    check((access(cpld, 0xC015) & 0x80) != 0 &&
          (access(cpld, 0xC017) & 0x80) != 0,
          "B05 DMA-denied ROM mapping writes do not change either mapping switch");

    (void)access(cpld, 0xC059, false);
    check(p_model->AN0 != 0, "B05 valid annunciator access changes its output");
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC058, false);
    p_model->DMA_N = TRUE;
    check(p_model->AN0 != 0,
          "B05 DMA-denied annunciator access leaves the output unchanged");

    const bool speaker_before = p_model->SPK_OUT;
    const bool cassette_before = p_model->CAS_OUT;
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC030, true);
    check(p_model->SPK_OUT == speaker_before && p_model->CAS_OUT == cassette_before,
          "B05 DMA-denied speaker access does not toggle either output");
    (void)access(cpld, 0xC020, false);
    check(p_model->SPK_OUT == speaker_before && p_model->CAS_OUT == cassette_before,
          "B05 DMA-denied cassette access does not toggle either output");
    p_model->DMA_N = TRUE;

    (void)access(cpld, 0xC055, false);
    (void)access(cpld, 0xC057, false);
    check((access(cpld, 0xC01C) & 0x80) != 0 &&
          (access(cpld, 0xC01D) & 0x80) != 0,
          "B05 PAGE2 and HIRES switches are set before denial checks");
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC054, false);
    (void)access(cpld, 0xC056, false);
    p_model->DMA_N = TRUE;
    check((access(cpld, 0xC01C) & 0x80) != 0 &&
          (access(cpld, 0xC01D) & 0x80) != 0,
          "B05 DMA-denied video soft-switch writes preserve PAGE2 and HIRES");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    (void)spi_exchange(cpld, 3, 0xFF);
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC083);
    (void)access(cpld, 0xC083);
    p_model->DMA_N = TRUE;
    (void)access(cpld, 0xD123, false, 0x5A);
    check(cpld.MMU.ram_en_n && cpld.MMU.bus_wr_n,
          "B05 DMA-denied language-card accesses do not enable a RAM write");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    (void)access(cpld, 0xC009, false); // Select the AUX zero page.
    (void)access(cpld, 0xC073, false, 0x00); // Physical AUX bank 1.
    (void)access(cpld, 0x0000, false, 0xA1);
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC073, false, 0x01); // Must not select AUX bank 2.
    p_model->DMA_N = TRUE;
    check(access(cpld, 0x0000) == 0xA1,
          "B05 DMA-denied C073 write cannot change the active AUX bank");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    (void)spi_exchange(cpld, 2, 0x55);
    const uint8_t keyboard_pending = access(cpld, 0xC000);
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC010, false);
    p_model->DMA_N = TRUE;
    check(access(cpld, 0xC000) == keyboard_pending && (keyboard_pending & 0x80),
          "B05 DMA-denied keyboard strobe write cannot clear the pending key");
    (void)access(cpld, 0xC010, false);
    check((access(cpld, 0xC000) & 0x80) == 0,
          "B05 valid keyboard strobe still clears pending state");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0xC070, false);
    check(p_model->rootp->cpld_top__DOT__PDL0 == 0,
          "B05 DMA-denied paddle trigger does not charge the paddle input");
    p_model->DMA_N = TRUE;
    (void)access(cpld, 0xC070, false);
    check(p_model->rootp->cpld_top__DOT__PDL0 != 0,
          "B05 valid paddle trigger retains the normal charge behavior");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    p_model->RESET = FALSE;
    (void)access(cpld, 0xC003, false);
    p_model->RESET = TRUE;
    check((access(cpld, 0xC013) & 0x80) == 0,
          "B05 reset-active C00x write cannot override reset initialization");

    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    memory_controller_init();
    (void)access(cpld, 0x0200, false, 0xA5);
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0x0200, false, 0x5A);
    (void)access(cpld, 0xD000);
    const bool dma_rom_strobe_denied = cpld.MMU.bus_rd_n &&
                                       !cpld.MMU.ram_driver_valid;
    p_model->DMA_N = TRUE;
    check(access(cpld, 0x0200) == 0xA5 && dma_rom_strobe_denied,
          "B05 DMA-denied RAM write and ROM read have no memory side effects");

    p_model->RESET = FALSE;
    (void)access(cpld, 0x0200, false, 0xC3);
    (void)access(cpld, 0xD000);
    const bool reset_rom_strobe_denied = cpld.MMU.bus_rd_n &&
                                         !cpld.MMU.ram_driver_valid;
    p_model->RESET = TRUE;
    check(access(cpld, 0x0200) == 0xA5 && reset_rom_strobe_denied,
          "B05 reset-denied RAM write and ROM read have no memory side effects");

    std::printf("B05 denied CPU-side effects: %u checks, %u failures\n",
                checks - checks_before, failures - failures_before);
}

static void test_system_spi(cpld_data_t &cpld)
{
    spi_exchange(cpld, 2, 0x55, true);
    expect_iou_read(cpld, 0xC000, 0xD5); // Selector 2 publishes the key and pending flag.
    expect_iou_read(cpld, 0xC010, 0x80); // Keyboard strobe status.
    const uint16_t status = spi_exchange(cpld, 5, 0);
    check((((status >> 8) & 0x1F) & (1 << 2)) != 0,
          "selector 5 reports the keyboard pending status bit");
    access(cpld, 0xC010, false, 0);
    check(access(cpld, 0xC000) == 0x55,
          "keyboard strobe clears pending without changing the keycode");
    const uint16_t cleared = spi_exchange(cpld, 5, 0);
    check((((cleared >> 8) & 0x1F) & (1 << 2)) == 0,
          "selector 5 reports keyboard pending cleared");

    for (uint8_t buttons : {0x05, 0x02}) {
        spi_exchange(cpld, 8, buttons);
        for (unsigned bit = 0; bit < 3; ++bit) {
            check(access(cpld, 0xC061 + bit) == ((buttons & (1 << bit)) ? 0x80 : 0),
                  "controller buttons appear at C061–C063");
        }
    }
    p_model->CAS_IN = 1;
    check(access(cpld, 0xC060) == 0x80, "cassette input reaches C060");
    p_model->CAS_IN = 0;
    check(access(cpld, 0xC060) == 0, "cassette input low clears C060 status");

    spi_exchange(cpld, 3, 2);
    spi_exchange(cpld, 4, 6);
    spi_exchange(cpld, 6, 15);
    spi_exchange(cpld, 7, 45);
    access(cpld, 0xC070);
    auto paddle_mask = [&]() {
        unsigned mask = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (access(cpld, 0xC064 + i) & 0x80) mask |= 1 << i;
        }
        return mask;
    };
    check(paddle_mask() == 15, "C070 starts all four paddle timers");
    const unsigned waits[] = {35, 65, 150, 400};
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned cycle = 0; cycle < waits[i]; ++cycle) access(cpld, 0x0200);
        check(paddle_mask() == (15u & (15u << (i + 1))),
              "each paddle expires at its independently configured interval");
    }
}

static void reset_test_rtl(cpld_data_t &cpld)
{
    rtl_model_reset(&cpld, cpld.mode);
    // Match the board-startup reset lifecycle; video memory is not cleared.
    sw_switch_reset();
}

static bool mailbox_registers_are_clear()
{
    // Observe the Verilated storage directly so disabled readback cannot hide a write.
    const auto &rtl = *p_model->rootp;
    return rtl.cpld_top__DOT__iomem_instance__DOT__reg_out_r == 0 &&
           rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int == 0 &&
           (rtl.cpld_top__DOT__u_spi_iface__DOT__reg_wr_pending_int ^
            rtl.cpld_top__DOT__u_spi_iface__DOT__reg_wr_pending_ext) == 0 &&
           (rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int ^
            rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_ext) == 0;
}

static bool mailbox_registers_match(uint8_t apple_byte, uint8_t reply_byte,
                                    bool write_pending, bool read_pending)
{
    const auto &rtl = *p_model->rootp;
    return rtl.cpld_top__DOT__iomem_instance__DOT__reg_out_r == apple_byte &&
           rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int == reply_byte &&
           (rtl.cpld_top__DOT__u_spi_iface__DOT__reg_wr_pending_int ^
            rtl.cpld_top__DOT__u_spi_iface__DOT__reg_wr_pending_ext) == write_pending &&
           (rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int ^
            rtl.cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_ext) == read_pending;
}

static void test_mailbox_isolation(cpld_data_t &cpld)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    reset_test_rtl(cpld);
    if (cpld.mode == CPLD_MODE_DESKTOP) {
        for (uint16_t address = 0xC0F0; address <= 0xC0FF; ++address) {
            access(cpld, address, false, 0xA5);
            const bool mailbox_address = (address & 3u) == 1u;
            check(cpld.MMU.DEVSEL_N &&
                  cpld.IOU.data_en_n == !mailbox_address,
                  "desktop bootstrap C0Fx routes to onboard IOMEM without selecting slot 7");
        }
        check(spi_exchange(cpld, 0, 0) == 0x1A5 &&
              mailbox_registers_match(0xA5, 0, false, false),
              "desktop bootstrap selector 0 consumes the captured mailbox byte");
        check(access(cpld, 0xC0F1) == 0,
              "desktop bootstrap mailbox write-pending flag clears after selector 0");
        (void)spi_exchange(cpld, 1, 0xA6);
        check(access(cpld, 0xC0F3) == 0x80 && access(cpld, 0xC0F2) == 0xA6 &&
              access(cpld, 0xC0F3) == 0,
              "desktop bootstrap selector 1 posts and CPU consumes the mailbox reply");

        access(cpld, 0xC046, false, 0);
        (void)access(cpld, 0xC0F1, false, 0xFF);
        check(!cpld.MMU.cpu_write_devsel_n && cpld.MMU.cpu_write_data_en_n &&
              cpld.MMU.DEVSEL_N && cpld.IOU.data_en_n,
              "desktop handoff releases C0Fx to external slot 7 and disables onboard IOMEM");
        (void)spi_exchange(cpld, 1, 0xFF);
        check(spi_exchange(cpld, 0, 0) == 0x2FF &&
              mailbox_registers_match(0xA5, 0xFF, false, true),
              "SPI selectors remain mode-independent after desktop handoff");
        for (uint16_t addr = 0xC0F0; addr <= 0xC0FF; ++addr) {
            access(cpld, addr, false, 0xFF);
            check(cpld.MMU.cpu_write_cycle_valid &&
                  cpld.MMU.cpu_write_address == addr &&
                  cpld.MMU.cpu_write_data_en_n &&
                  !cpld.MMU.cpu_write_devsel_n &&
                  cpld.IOU.data_en_n && cpld.MMU.DEVSEL_N,
                  "desktop post-handoff C0Fx belongs to the external slot-7 bus");
        }
        for (uint16_t addr = 0xC0F0; addr <= 0xC0FF; ++addr) {
            access(cpld, addr);
            check(cpld.IOU.data_en_n && !cpld.MMU.DEVSEL_N &&
                  mailbox_registers_match(0xA5, 0xFF, false, true),
                  "desktop post-handoff C0Fx read leaves onboard mailbox state unchanged");
        }
        check(spi_exchange(cpld, 5, 0) == 0x2FF,
              "desktop status selectors remain available after IOMEM handoff");
    } else {
        access(cpld, 0xC0F1, false, 0x00);
        check(spi_exchange(cpld, 0, 0) == 0x100, "integrated mailbox consumes seeded zero");
        spi_exchange(cpld, 1, 0xA6);
        p_model->DMA_N = 0;
        for (uint16_t base : {0xC0F0, 0xC0F4, 0xC0F8, 0xC0FC}) {
            access(cpld, base + 1, false, 0xFF);
            check(cpld.IOU.data_en_n, "DMA denial disables integrated mailbox writes including aliases");
            access(cpld, base + 2);
            check(cpld.IOU.data_en_n, "DMA denial disables integrated reply reads including aliases");
            access(cpld, base + 3);
            check(cpld.IOU.data_en_n, "DMA denial disables integrated status reads including aliases");
        }
        p_model->DMA_N = 1;
        check(spi_exchange(cpld, 0, 0) == 0x2FF,
              "denied writes leave Apple-write mailbox empty");
        check(access(cpld, 0xC0F3) == 0x80 && access(cpld, 0xC0F2) == 0xA6,
              "denied reads do not consume the pending reply");
        access(cpld, 0xC0F1, false, 0xFF);
        spi_exchange(cpld, 1, 0xFF);
        reset_test_rtl(cpld);
        check(spi_exchange(cpld, 5, 0) == 0xFF && mailbox_registers_are_clear(),
              "reset clears both pending flags after integrated traffic");
        check(spi_exchange(cpld, 0, 0) == 0xFF && access(cpld, 0xC0F2) == 0,
              "reset clears both mailbox data registers");
        access(cpld, 0xC046, false, 0);
        access(cpld, 0xC0F1, false, 0x77);
        check(spi_exchange(cpld, 0, 0) == 0x177,
              "integrated IOMEM remains available after bootstrap handoff");
    }
    std::printf("%s M06 mailbox isolation: %u checks, %u failures\n",
                cpld.mode == CPLD_MODE_DESKTOP ? "Desktop" : "Integrated",
                checks - checks_before, failures - failures_before);
}

static bool drive_unqualified_c073_write(cpld_data_t &cpld, uint8_t value, bool reset_active,
                                         bool dma_granted)
{
    // This direct pin helper represents a deliberately rejected reset/DMA
    // cycle, so it must not submit a CPU transaction to the video observer.
    rtl_model_t *rtl = p_model;
    rtl->RESET = reset_active ? FALSE : TRUE;
    rtl->DMA_N = dma_granted ? TRUE : FALSE;
    (void)wait_generated_phase(cpld, false);
    rtl->ADDR = 0xC073;
    rtl->CPU_RW = FALSE;
    rtl->DATA = value;
    rtl->eval();
    (void)wait_generated_phase(cpld, true);
    const bool write_strobe_inactive = rtl->BUS_WR_N != 0;
    (void)wait_generated_phase(cpld, false);
    rtl->eval();
    rtl->RESET = TRUE;
    rtl->DMA_N = TRUE;
    rtl->CPU_RW = TRUE;
    rtl->eval();
    return write_strobe_inactive;
}

static bool paddle_0_is_active(cpld_data_t &cpld)
{
    return (access(cpld, 0xC064) & 0x80) != 0;
}

static void phase_directed_c073_write(cpld_data_t &cpld, uint8_t early_value,
                                      uint8_t valid_value)
{
    rtl_model_t *rtl = p_model;
    (void)wait_generated_phase(cpld, false);
    rtl->RESET = TRUE;
    rtl->DMA_N = TRUE;
    rtl->ADDR = 0xC073;
    rtl->CPU_RW = FALSE;
    rtl->DATA = early_value;
    rtl->eval();

    // The W65C02 write data is stale before the active edge. The valid byte
    // arrives after PHI_0 rises and remains present through falling-edge
    // capture. The next AUX bus cycle observes the selected bank through the
    // normal registered address path.
    (void)wait_generated_phase(cpld, true);
    rtl->DATA = valid_value;
    rtl->eval();
    (void)wait_generated_phase(cpld, false);
    rtl->eval();

    // This helper drives RTL directly for the late-data phase test, then
    // submits the same completed CPU write to the independent observer.
    mmu_controller_access(0xC073, valid_value, FALSE);
}

static void expect_unselected_iostb(cpld_data_t &cpld, const char *message)
{
    (void)access(cpld, 0xC800);
    check(cpld.MMU.ram_en_n && cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n, message);
}

static void test_auxiliary_memory(cpld_data_t &cpld)
{
    reset_test_rtl(cpld);
    check(RAM_MEMORY_SIZE == 0x80000u,
          "physical SRAM model spans eight 64 KiB banks");

    // C070 retains its existing decode and starts the paddle timer.
    (void)access(cpld, 0xC070);
    check(paddle_0_is_active(cpld),
          "C070 still starts the paddle timer from idle");

    reset_test_rtl(cpld);

    // Reads, reset-owned writes and DMA-owned writes cannot trigger the new
    // C073 strobe or start the paddle timer from idle.
    (void)access(cpld, 0xC073);
    check(!paddle_0_is_active(cpld),
          "C073 reads leave an idle paddle timer idle");

    const bool dma_strobes_inactive = drive_unqualified_c073_write(cpld, 2, false, false);
    check(dma_strobes_inactive,
          "DMA-owned C073 writes leave the memory write strobe inactive");
    check(!paddle_0_is_active(cpld),
          "DMA-owned C073 writes do not start the paddle timer from idle");

    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x1BFFFu,
          "DMA-owned C073 write leaves the reset-selected AUX bank unchanged");

    const bool reset_strobes_inactive = drive_unqualified_c073_write(cpld, 7, true, true);
    check(reset_strobes_inactive,
          "reset-owned C073 writes leave the memory write strobe inactive");
    check(!paddle_0_is_active(cpld),
          "reset-owned C073 writes do not start the paddle timer from idle");

    (void)access(cpld, 0xC003, false); // Reset clears direction latches.
    (void)access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x1BFFFu,
          "reset-owned C073 write forces logical bank zero");

    // Exercise a real high-phase data transition. The early byte selects
    // logical bank 2; the valid late byte selects logical bank 4. Follow with
    // a second back-to-back write whose high bits alias logical bank 7/AUX0.
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x1BFFFu,
          "phase-directed C073 test begins in the known old AUX bank");
    phase_directed_c073_write(cpld, 2, 4);
    (void)access(cpld, 0xBFFF);
    // The former posedge capture would keep stale logical bank 2 here (bank 3
    // physically), so this assertion is a regression guard for R01.
    check(cpld.MMU.mem_address == 0x5BFFFu && cpld.MMU.ram_driver_valid &&
          !cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B04 C073 write-to-AUX read uses late data and exclusive SRAM ownership");

    // Consecutive writes use different early/late bytes; the high bits in the
    // final late byte are ignored and logical bank 7 aliases AUX0.
    phase_directed_c073_write(cpld, 6, 1);
    phase_directed_c073_write(cpld, 6, 0xF7);
    (void)access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x1BFFFu,
          "consecutive C073 writes capture the late low bits and alias logical bank 7 to AUX0");
    check(paddle_0_is_active(cpld),
          "granted C073 write starts the paddle timer from idle");

    // The hardware register consumes only bits 2..0. Sweep every possible
    // byte value and prove the resulting auxiliary physical bank and boundary
    // byte through actual consolidated RTL memory cycles.
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    for (unsigned value = 0; value < 256; ++value) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(value));
        (void)access(cpld, 0xBFFF, false, static_cast<uint8_t>(value));
        const uint32_t logical = value & 7u;
        const uint32_t expected_bank = logical == 7u ? 1u : logical + 1u;
        const uint8_t result = access(cpld, 0xBFFF);
        check(cpld.MMU.mem_address == (expected_bank << 16 | 0xBFFFu) &&
              result == static_cast<uint8_t>(value),
              "all C073 data values alias by low three bits and keep bank boundaries isolated");
    }

    // MAIN never follows the extended-bank selector.
    (void)access(cpld, 0xC073, false, 7);
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC002, false); // RAMRD -> MAIN
    (void)access(cpld, 0xBFFF, false, 0xD1);
    const uint8_t main_sentinel = access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x0BFFFu && main_sentinel == 0xD1,
          "MAIN cycles always select physical bank zero");

    // Read-only accesses at C073 cannot alter the selected AUX bank.
    (void)access(cpld, 0xC073, false, 5);
    (void)access(cpld, 0xC073);
    (void)access(cpld, 0xC003, false);
    const uint8_t bank_six = access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x6BFFFu && bank_six == 0xFD,
          "C073 reads leave the write-selected auxiliary bank unchanged");

    // C073 changes are accepted only on a granted, non-reset CPU write.
    const bool dma_strobe_inactive = drive_unqualified_c073_write(cpld, 2, false, false);
    const uint8_t after_dma = access(cpld, 0xBFFF);
    check(dma_strobe_inactive && cpld.MMU.mem_address == 0x6BFFFu && after_dma == 0xFD,
          "DMA-owned C073 writes neither capture nor assert BUS_WR_N");
    const bool reset_strobe_inactive = drive_unqualified_c073_write(cpld, 7, true, true);
    // RESET also clears the physical RAMRD soft switch. Re-select AUX before
    // observing that the auxiliary bank register itself reset to logical 0.
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    const uint8_t after_reset = access(cpld, 0xBFFF);
    check(reset_strobe_inactive && cpld.MMU.mem_address == 0x1BFFFu,
          "reset forces the agreed logical bank zero despite a concurrent C073 write");

    // Reproduce the RamWorks III manual's descending identifier/complement
    // write followed by an ascending readback scan. The discovered identifiers
    // come from memory aliasing; the test does not hardcode their values.
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0xC008, false); // Keep the sentinels in MAIN.
    (void)access(cpld, 0x0000, false, 0xA5);
    (void)access(cpld, 0x0001, false, 0x5A);
    (void)access(cpld, 0xC009, false); // Alternate zero page -> AUX.
    for (int candidate = 0x7F; candidate >= 0; --candidate) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(candidate));
        (void)access(cpld, 0x0000, false, static_cast<uint8_t>(candidate));
        (void)access(cpld, 0x0001, false, static_cast<uint8_t>(candidate ^ 0xFF));
    }

    std::vector<unsigned> detected_ids;
    std::vector<unsigned> detected_physical_banks;
    for (unsigned candidate = 0; candidate <= 0x7F; ++candidate) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(candidate));
        const uint8_t identifier = access(cpld, 0x0000);
        const uint8_t complement = access(cpld, 0x0001);
        if (identifier == candidate && complement == static_cast<uint8_t>(candidate ^ 0xFF)) {
            detected_ids.push_back(candidate);
            detected_physical_banks.push_back(cpld.MMU.mem_address >> 16);
        }
    }
    bool seven_distinct_aux_banks = detected_ids.size() == 7 &&
                                    detected_physical_banks.size() == 7;
    for (size_t i = 0; i < detected_physical_banks.size(); ++i) {
        seven_distinct_aux_banks = seven_distinct_aux_banks &&
                                   detected_physical_banks[i] >= 1 &&
                                   detected_physical_banks[i] <= 7;
        for (size_t j = i + 1; j < detected_physical_banks.size(); ++j) {
            seven_distinct_aux_banks = seven_distinct_aux_banks &&
                                       detected_physical_banks[i] != detected_physical_banks[j];
        }
    }
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0xC008, false); // Return zero page to MAIN.
    const uint8_t main_zero = access(cpld, 0x0000);
    const uint8_t main_one = access(cpld, 0x0001);
    check(seven_distinct_aux_banks && main_zero == 0xA5 && main_one == 0x5A,
          "RamWorks-style candidate scan finds seven distinct AUX banks and preserves MAIN sentinels");
    if (seven_distinct_aux_banks) {
        std::printf("RamWorks-style scan found 7 AUX banks at candidate IDs:");
        for (unsigned id : detected_ids) std::printf(" %02X", id);
        std::printf("\n");
    }

    // Bank 0/1 aliases share the standard AUX0 video plane. Extended banks
    // remain invisible to the video mirror while MAIN and AUX0 stay visible.
    mmu_controller_init();
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0xC004, false);
    (void)access(cpld, 0x0400, false, 0x11);
    (void)access(cpld, 0xC005, false);
    (void)access(cpld, 0x0400, false, 0x22);
    uint16_t video_pair = mmu_controller_read_16(0x0400);
    check((video_pair & 0xFFu) == 0x11 && (video_pair >> 8) == 0x22,
          "video observer tracks MAIN and standard AUX0 text bytes");
    (void)access(cpld, 0xC073, false, 1);
    (void)access(cpld, 0x0400, false, 0x33);
    video_pair = mmu_controller_read_16(0x0400);
    check((video_pair & 0xFFu) == 0x11 && (video_pair >> 8) == 0x22,
          "writes to extended AUX1 cannot corrupt displayed AUX0 text");
    (void)access(cpld, 0xC073, false, 7);
    (void)access(cpld, 0x0400, false, 0x44);
    video_pair = mmu_controller_read_16(0x0400);
    check((video_pair & 0xFFu) == 0x11 && (video_pair >> 8) == 0x44,
          "logical bank 7 aliases the standard AUX0 video plane");

    // 80STORE/PAGE2 select auxiliary memory for lores and, with HIRES, for
    // hires; the direction switches select MAIN/AUX when those overrides do
    // not apply.
    (void)access(cpld, 0xC001, false); // 80STORE on
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0x0400, false, 0x66);
    const bool lores_page2_aux = cpld.MMU.mem_address == 0x70400u;
    (void)access(cpld, 0xC054, false); // PAGE2 off
    (void)access(cpld, 0x0400, false, 0x77);
    const bool lores_page1_main = cpld.MMU.mem_address == 0x00400u;
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC057, false); // HIRES on
    (void)access(cpld, 0x2000, false, 0x88);
    const bool hires_page2_aux = cpld.MMU.mem_address == 0x72000u;
    (void)access(cpld, 0xC056, false); // HIRES off
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0x2000, false, 0x99);
    const bool hires_without_page_override_main = cpld.MMU.mem_address == 0x02000u;
    check(lores_page2_aux && lores_page1_main && hires_page2_aux &&
          hires_without_page_override_main,
          "80STORE, PAGE2, HIRES and RAMWR preserve Apple IIe bank priority");

    // RAMRD and RAMWR are independent. ALTZP selects AUX independently of
    // their state, and the language-card A12 choice remains below the bank.
    (void)access(cpld, 0xC000, false); // 80STORE off
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 5);
    (void)access(cpld, 0x2000);
    const bool ramrd_aux = cpld.MMU.mem_address == 0x62000u;
    (void)access(cpld, 0x2000, false, 0xB2);
    const bool ramwr_main = cpld.MMU.mem_address == 0x02000u;
    (void)access(cpld, 0xC009, false); // ALTZP on
    (void)access(cpld, 0x0000);
    const bool altzp_aux = cpld.MMU.mem_address == 0x60000u;
    (void)access(cpld, 0xC083, false);
    (void)access(cpld, 0xC083, false);
    (void)access(cpld, 0xD123);
    const bool language_card_a12_high = cpld.MMU.mem_address == 0x6D123u;
    (void)access(cpld, 0xC08B, false);
    (void)access(cpld, 0xD123);
    const bool language_card_a12_low = cpld.MMU.mem_address == 0x6C123u;
    (void)access(cpld, 0xC082, false); // LC RAM disabled/read-only.
    (void)access(cpld, 0xD123, false, 0xFE);
    const bool language_card_write_protected = cpld.MMU.ram_en_n &&
                                               cpld.MMU.bus_wr_n;
    check(ramrd_aux && ramwr_main && altzp_aux && language_card_a12_high &&
          language_card_a12_low && language_card_write_protected,
          "RAMRD/RAMWR, ALTZP, language-card A12 and write protection compose with AUX banking");

    // The last physical byte (bank 7, CPU $FFFF) is reachable through the
    // language card, proving A18/A17/A16 are functional rather than aliases.
    (void)access(cpld, 0xC009, false);
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0xC083, false);
    (void)access(cpld, 0xC083, false);
    (void)access(cpld, 0xFFFF, false, 0x7E);
    uint8_t top_byte = 0;
    const bool top_inspected = memory_controller_inspect_physical(0x7FFFFu, &top_byte);
    check(cpld.MMU.mem_address == 0x7FFFFu && top_inspected && top_byte == 0x7E,
          "physical bank 7 reaches SRAM address $7FFFF through an actual language-card write");

    (void)access(cpld, 0xC046, false); // Hand off before checking bank-6/7 aliases.
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX.
    for (unsigned logical = 0; logical < 8; ++logical) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(logical));
        (void)access(cpld, 0xBFFF);
        const uint32_t expected_bank = logical < 6 ? logical + 1u : 1u;
        check(cpld.MMU.mem_address == (expected_bank << 16 | 0xBFFFu),
              "post-C046 AUX6 and AUX7 mirror AUX0 while AUX0-AUX5 keep their bank selection");
    }
    (void)access(cpld, 0xC008, false); // Keep discovery sentinels in MAIN.
    (void)access(cpld, 0x0000, false, 0xA5);
    (void)access(cpld, 0x0001, false, 0x5A);
    (void)access(cpld, 0xC009, false); // Alternate zero page -> AUX.
    for (int candidate = 7; candidate >= 0; --candidate) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(candidate));
        (void)access(cpld, 0x0000, false, static_cast<uint8_t>(candidate));
        (void)access(cpld, 0x0001, false,
                     static_cast<uint8_t>(candidate ^ 0xFF));
    }
    std::vector<unsigned> post_boot_detected_ids;
    std::vector<unsigned> post_boot_detected_banks;
    for (unsigned candidate = 0; candidate <= 7; ++candidate) {
        (void)access(cpld, 0xC073, false, static_cast<uint8_t>(candidate));
        const uint8_t identifier = access(cpld, 0x0000);
        const uint8_t complement = access(cpld, 0x0001);
        if (identifier == candidate && complement == static_cast<uint8_t>(candidate ^ 0xFFu)) {
            post_boot_detected_ids.push_back(candidate);
            post_boot_detected_banks.push_back(cpld.MMU.mem_address >> 16);
        }
    }
    bool six_aux_banks = post_boot_detected_ids.size() == 6 &&
                         post_boot_detected_banks.size() == 6;
    for (size_t i = 0; i < post_boot_detected_banks.size(); ++i) {
        six_aux_banks = six_aux_banks && post_boot_detected_banks[i] >= 1 &&
                        post_boot_detected_banks[i] <= 6;
        for (size_t j = i + 1; j < post_boot_detected_banks.size(); ++j) {
            six_aux_banks = six_aux_banks &&
                            post_boot_detected_banks[i] != post_boot_detected_banks[j];
        }
    }
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0xC008, false); // Return zero page to MAIN.
    check(six_aux_banks && access(cpld, 0x0000) == 0xA5 &&
          access(cpld, 0x0001) == 0x5A,
          "post-C046 RamWorks-style scan discovers six AUX banks and aliases AUX6/7 to AUX0");
    if (six_aux_banks) {
        std::printf("Post-C046 RamWorks-style scan found 6 AUX banks at candidate IDs:");
        for (unsigned id : post_boot_detected_ids) std::printf(" %02X", id);
        std::printf("\n");
    }
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 0,
          "video observer mirrors a previously selected AUX6 to AUX0 at bootstrap handoff");
    uint8_t bank7_before_handoff_write = 0;
    check(memory_controller_inspect_physical(0x7BFFFu, &bank7_before_handoff_write),
          "inspect the former AUX6 sentinel before a post-handoff alias write");
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX.
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0xBFFF, false, 0xAB);
    uint8_t bank7_after_handoff_write = 0;
    check(cpld.MMU.mem_address == 0x1BFFFu &&
          memory_controller_inspect_physical(0x7BFFFu, &bank7_after_handoff_write) &&
          bank7_after_handoff_write == bank7_before_handoff_write,
          "post-C046 AUX6 write reaches AUX0 without changing physical bank 7");

    // The LS259 soft-switch latches are edge-reset. Restore every switch this
    // directed test may have changed before resetting the rest of the model.
    for (uint16_t address : {0xC000, 0xC002, 0xC004, 0xC006,
                             0xC008, 0xC00A, 0xC00C, 0xC00E,
                             0xC050, 0xC052, 0xC054, 0xC056,
                             0xC058, 0xC05A, 0xC05C, 0xC05E}) {
        (void)access(cpld, address, false);
    }
    rtl_model_reset(&cpld, cpld.mode);
    mmu_controller_init();
    memory_controller_init();
}

static uint16_t video_pair_at(uint16_t address)
{
    return mmu_controller_read_16(address);
}

static void expect_video_pair(uint16_t address, uint8_t main_byte,
                              uint8_t aux0_byte, const char *message)
{
    const uint16_t pair = video_pair_at(address);
    check((pair & 0xFFu) == main_byte && (pair >> 8) == aux0_byte, message);
}

static bool_t attempt_raw_c073_transaction(cpld_data_t &cpld, uint8_t value,
                                            bool reset_active,
                                            bool dma_granted)
{
    p_model->RESET = reset_active ? FALSE : TRUE;
    p_model->DMA_N = dma_granted ? TRUE : FALSE;
    const bool_t accepted = observe_completed_cpu_cycle(cpld, 0xC073,
                                                         false, value);
    p_model->RESET = TRUE;
    p_model->DMA_N = TRUE;
    p_model->eval();
    return accepted;
}

static void test_video_observer(cpld_data_t &cpld)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    reset_test_rtl(cpld);
    mmu_controller_init();

    // Text/lores page 1 follows 80STORE/PAGE2 when enabled; otherwise the
    // write destination follows RAMWR, independently of RAMRD and C073.
    (void)access(cpld, 0xC000, false); // 80STORE off
    (void)access(cpld, 0xC054, false); // PAGE2 off
    (void)access(cpld, 0xC056, false); // HIRES off
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0x0400, false, 0x11);
    expect_video_pair(0x0400, 0x11, 0xA0,
                      "text page 1 mirrors MAIN even when an extended AUX bank is selected");

    (void)access(cpld, 0xC005, false); // RAMWR -> AUX, RAMRD remains AUX.
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x0400, false, 0x22);
    expect_video_pair(0x0400, 0x11, 0x22,
                      "text page 1 mirrors AUX0 from RAMWR selection");
    for (uint8_t bank = 1; bank <= 6; ++bank) {
        (void)access(cpld, 0xC073, false, bank);
        (void)access(cpld, 0x0400, false, (uint8_t)(0x30 + bank));
        expect_video_pair(0x0400, 0x11, 0x22,
                          "text page 1 ignores extended AUX1 through AUX6 writes");
    }

    // 80STORE overrides RAMWR only for page 1. PAGE2 chooses the shadow lane.
    (void)access(cpld, 0xC001, false); // 80STORE on
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x0401, false, 0x12);
    expect_video_pair(0x0401, 0xA0, 0x12,
                      "80STORE plus PAGE2 routes text page 1 writes to AUX0");
    (void)access(cpld, 0xC054, false); // PAGE2 off
    (void)access(cpld, 0x0401, false, 0x13);
    expect_video_pair(0x0401, 0x13, 0x12,
                      "text page 1 PAGE1 fallback routes 80STORE writes to MAIN");

    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0xC073); // Bank register reads are inert.
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 6,
          "C073 read leaves the independent video bank mirror unchanged");
    (void)access(cpld, 0xC073, false, 1);
    (void)access(cpld, 0xC073, false, 0xF7); // high bits ignored, 7 aliases 0.
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 0,
          "back-to-back C073 writes retain only low bits and normalize bank 7 to AUX0");
    (void)access(cpld, 0xC000, false); // 80STORE off; RAMWR selects the video lane.
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX
    (void)access(cpld, 0x0400, false, 0x77);
    expect_video_pair(0x0400, 0x11, 0x77,
                      "C073 logical bank 7 and ignored upper bits mirror standard AUX0");

    // Text/lores page 2 ignores 80STORE/PAGE2 and follows RAMWR. RAMRD is
    // deliberately AUX while the first write targets MAIN.
    (void)access(cpld, 0xC001, false); // 80STORE on
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 3);
    (void)access(cpld, 0x0800, false, 0x21);
    expect_video_pair(0x0800, 0x21, 0xA0,
                      "text page 2 uses RAMWR MAIN despite 80STORE and PAGE2");
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x0800, false, 0x22);
    expect_video_pair(0x0800, 0x21, 0x22,
                      "text page 2 mirrors AUX0 selected by RAMWR");
    for (uint8_t bank = 1; bank <= 6; ++bank) {
        (void)access(cpld, 0xC073, false, bank);
        (void)access(cpld, 0x0800, false, (uint8_t)(0x40 + bank));
        expect_video_pair(0x0800, 0x21, 0x22,
                          "text page 2 ignores extended AUX1 through AUX6 writes");
    }
    const uint16_t text_page2_before_read = video_pair_at(0x0800);
    (void)access(cpld, 0x0800);
    check(video_pair_at(0x0800) == text_page2_before_read,
          "text page 2 CPU reads never update the video shadow");

    // Hires page 1 uses PAGE2 only when both 80STORE and HIRES are enabled;
    // otherwise its video mapping falls back to RAMWR.
    (void)access(cpld, 0xC001, false); // 80STORE on
    (void)access(cpld, 0xC057, false); // HIRES on
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    for (uint8_t bank = 1; bank <= 6; ++bank) {
        (void)access(cpld, 0xC073, false, bank);
        (void)access(cpld, 0x2000, false, (uint8_t)(0x50 + bank));
        expect_video_pair(0x2000, 0xA0, 0xA0,
                          "80STORE HIRES PAGE2 selects extended AUX and does not mirror it");
    }
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x2000, false, 0x52);
    expect_video_pair(0x2000, 0xA0, 0x52,
                      "80STORE HIRES PAGE2 selects standard AUX0 for video");
    (void)access(cpld, 0xC056, false); // HIRES off; PAGE2 no longer overrides.
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0x2001, false, 0x53);
    expect_video_pair(0x2001, 0x53, 0xA0,
                      "hires page 1 falls back to RAMWR when HIRES is off");
    (void)access(cpld, 0xC000, false); // 80STORE off
    (void)access(cpld, 0xC057, false); // HIRES on without 80STORE.
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x2002, false, 0x54);
    expect_video_pair(0x2002, 0xA0, 0x54,
                      "hires page 1 falls back to RAMWR when 80STORE is off");
    const uint16_t hires_page1_before_read = video_pair_at(0x2002);
    (void)access(cpld, 0x2002);
    check(video_pair_at(0x2002) == hires_page1_before_read,
          "hires page 1 CPU reads never update the video shadow");

    // Hires page 2 always uses RAMWR, even with 80STORE, PAGE2 and HIRES on.
    (void)access(cpld, 0xC001, false); // 80STORE on
    (void)access(cpld, 0xC055, false); // PAGE2 on
    (void)access(cpld, 0xC057, false); // HIRES on
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN
    (void)access(cpld, 0xC073, false, 6);
    (void)access(cpld, 0x4000, false, 0x61);
    expect_video_pair(0x4000, 0x61, 0xA0,
                      "hires page 2 follows RAMWR MAIN despite page soft switches and extended AUX");
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX
    (void)access(cpld, 0xC073, false, 0);
    (void)access(cpld, 0x4000, false, 0x62);
    expect_video_pair(0x4000, 0x61, 0x62,
                      "hires page 2 mirrors AUX0 selected by RAMWR");
    for (uint8_t bank = 1; bank <= 6; ++bank) {
        (void)access(cpld, 0xC073, false, bank);
        (void)access(cpld, 0x4000, false, (uint8_t)(0x60 + bank));
        expect_video_pair(0x4000, 0x61, 0x62,
                          "hires page 2 ignores extended AUX1 through AUX6 writes");
    }
    const uint16_t hires_page2_before_read = video_pair_at(0x4000);
    (void)access(cpld, 0x4000);
    check(video_pair_at(0x4000) == hires_page2_before_read,
          "hires page 2 CPU reads never update the video shadow");

    // A system reset resets the observer bank mirror and physical RTL bank,
    // while preserving already-shadowed display bytes.
    const uint16_t before_reset = video_pair_at(0x4000);
    (void)access(cpld, 0xC073, false, 5);
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 5,
          "pre-reset observer bank mirror holds the selected extended bank");
    reset_test_rtl(cpld);
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 0 &&
          video_pair_at(0x4000) == before_reset,
          "system reset synchronizes C073 mirror to bank zero without clearing video RAM");

    // Raw reset/DMA ownership invalidates an otherwise well-formed C073 CPU
    // write. DMA denial preserves the mirror; system reset uses the existing
    // sw_switch_reset lifecycle to synchronize the mirror with the CPLD.
    (void)access(cpld, 0xC073, false, 3);
    const bool_t dma_cycle_accepted = attempt_raw_c073_transaction(cpld, 7,
                                                                   false, false);
    check(!dma_cycle_accepted &&
          mmu_controller_read_sw_switch(SW_AUX_BANK) == 3,
          "DMA-denied C073 transaction is rejected at the raw bus validity boundary");
    const bool_t reset_cycle_accepted = attempt_raw_c073_transaction(cpld, 6,
                                                                     true, true);
    check(!reset_cycle_accepted &&
          mmu_controller_read_sw_switch(SW_AUX_BANK) == 3,
          "reset-active C073 transaction is rejected instead of mirrored as a write");
    reset_test_rtl(cpld);
    check(mmu_controller_read_sw_switch(SW_AUX_BANK) == 0 &&
          video_pair_at(0x4000) == before_reset,
          "reset lifecycle resynchronizes the mirror and preserves display contents");
    std::printf("R06 directed video mapping/C073: %u checks, %u failures\n",
                checks - checks_before, failures - failures_before);
}

static void emit_lda_immediate(std::vector<uint8_t> &program, uint8_t value)
{
    program.push_back(0xA9);
    program.push_back(value);
}

static void emit_lda_absolute(std::vector<uint8_t> &program, uint16_t address)
{
    program.push_back(0xAD);
    program.push_back((uint8_t)address);
    program.push_back((uint8_t)(address >> 8));
}

static void emit_sta_absolute(std::vector<uint8_t> &program, uint16_t address)
{
    program.push_back(0x8D);
    program.push_back((uint8_t)address);
    program.push_back((uint8_t)(address >> 8));
}

static void test_board_service_video_observer(cpld_data_t &cpld)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    constexpr uint16_t code_base = 0x6000;
    reset_test_rtl(cpld);
    mmu_controller_init();
    // The external TTL soft-switch latches are not cleared by the direct RTL
    // fixture reset. Put every mapping input used by this CPU fixture in a
    // known state through its real CPU-visible switch before loading code.
    (void)access(cpld, 0xC000, false); // 80STORE off.
    (void)access(cpld, 0xC002, false); // RAMRD -> MAIN.
    (void)access(cpld, 0xC004, false); // RAMWR -> MAIN.
    (void)access(cpld, 0xC008, false); // ALTZP off.
    (void)access(cpld, 0xC054, false); // PAGE1.
    (void)access(cpld, 0xC056, false); // HIRES off.

    // This is a small CPU program, not direct MMU or physical-address input.
    // Its code is present in MAIN and AUX0 so it keeps executing when the
    // program selects AUX for CPU reads. It writes and reads both video lanes.
    std::vector<uint8_t> program;
    emit_lda_immediate(program, 0x11);
    emit_sta_absolute(program, 0x0400); // MAIN sentinel.
    emit_lda_immediate(program, 1);
    emit_sta_absolute(program, 0xC005); // RAMWR -> AUX.
    emit_lda_immediate(program, 0x22);
    emit_sta_absolute(program, 0x0400); // AUX0 video sentinel.
    emit_lda_immediate(program, 0);
    emit_sta_absolute(program, 0xC004); // RAMWR -> MAIN.
    emit_lda_immediate(program, 1);
    emit_sta_absolute(program, 0xC003); // RAMRD -> AUX0.
    emit_lda_absolute(program, 0x0400); // CPU reads AUX0 = 0x22.
    emit_sta_absolute(program, 0x0201);
    emit_lda_immediate(program, 0);
    emit_sta_absolute(program, 0xC002); // RAMRD -> MAIN.
    emit_lda_absolute(program, 0x0400); // CPU reads MAIN = 0x11.
    emit_sta_absolute(program, 0x0202);
    emit_lda_immediate(program, 0x5A);
    emit_sta_absolute(program, 0x0204); // Completion marker.
    const uint16_t loop_address = (uint16_t)(code_base + program.size());
    program.push_back(0x4C); // JMP to self after the directed bus sequence.
    program.push_back((uint8_t)loop_address);
    program.push_back((uint8_t)(loop_address >> 8));

    for (size_t offset = 0; offset < program.size(); ++offset) {
        (void)access(cpld, (uint16_t)(code_base + offset), false, program[offset]);
    }
    (void)access(cpld, 0xC005, false); // RAMWR -> AUX0 for the executable copy.
    for (size_t offset = 0; offset < program.size(); ++offset) {
        (void)access(cpld, (uint16_t)(code_base + offset), false, program[offset]);
    }
    (void)access(cpld, 0xC004, false); // Restore RAMWR -> MAIN.
    const uint8_t first_opcode = access(cpld, code_base);
    check(first_opcode == program[0],
          "production CPU fixture program is readable from main RAM before execution");

    rtl_access_t cpu{};
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    cpu.regs.pc = code_base;
    for (unsigned cycle = 0; cycle < 512; ++cycle) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
    }

    (void)access(cpld, 0xC002, false); // Read the recorded values from MAIN.
    const uint8_t aux0_readback = access(cpld, 0x0201);
    const uint8_t main_readback = access(cpld, 0x0202);
    const uint8_t completion = access(cpld, 0x0204);
    const uint16_t video_pair = video_pair_at(0x0400);
    check(completion == 0x5A && aux0_readback == 0x22 && main_readback == 0x11,
          "production board-service CPU cycles read back MAIN and AUX0 SRAM values");
    check((video_pair & 0xFFu) == main_readback &&
          (video_pair >> 8) == aux0_readback,
          "independent CPU-bus video shadow matches the production MAIN/AUX0 readbacks");
    std::printf("R06 production board-service/RTL readback: %u checks, %u failures\n",
                checks - checks_before, failures - failures_before);
}

static void expect_rom(cpld_data_t &cpld, uint16_t cpu, uint32_t image_offset,
                       uint8_t byte)
{
    const uint8_t data = access(cpld, cpu);
    const uint32_t expected_physical = 0x70000u + image_offset;
    uint8_t inspected = 0;
    const bool inspect_ok = memory_controller_inspect_physical(expected_physical,
                                                               &inspected);
    ++checks;
    if (data != byte || cpld.MMU.mem_address >= RAM_MEMORY_SIZE ||
        cpld.MMU.mem_address != expected_physical || !inspect_ok || inspected != byte ||
        cpld.MMU.bus_rd_n || !cpld.MMU.bus_wr_n ||
        !cpld.MMU.ram_driver_valid || cpld.MMU.cpld_driver_valid) {
        ++failures;
        printf("FAIL $%04X: read $%02X from $%05X; expected $%02X at SRAM $%05X\n",
               cpu, data, cpld.MMU.mem_address, byte, expected_physical);
    }
}

static void expect_apple_rom(cpld_data_t &cpld, uint16_t cpu)
{
    expect_rom(cpld, cpu, cpu, apple_rom_bin[cpu - 0x8000]);
}

static constexpr unsigned compiled_slots[] = {1, 2, 4, 5, 6, 7};

static bool read_export(const char *path, uint8_t *bytes)
{
    const bool written = rom_backing_write_image(path) == 0;
    check(written, "export the ROM from the initialized board controller");
    if (!written) {
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char *>(bytes), ROM_BACKING_SIZE);
    const bool complete = input && input.peek() == EOF && !input.bad();
    check(complete, "export contains exactly 131072 bytes");
    if (!complete) {
        return false;
    }

    // Check the whole file, including the IOSEL padding and unused regions.
    static uint8_t expected[0x20000];
    static_assert(sizeof(expected) == ROM_BACKING_SIZE, "128 KiB ROM backing");
    memcpy(expected + 0x8000, apple_rom_bin, sizeof(apple_rom_bin));
    const unsigned offsets[] = {0x000, 0x0FF, 0x100, 0x7FF, 0x800, 0xFFE, 0xFFF};
    for (unsigned slot : compiled_slots) {
        for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
            expected[slot * 0x1000 + offsets[i]] = 0x10 * (i + 1) + slot;
        }
    }
    check(memcmp(bytes, expected, sizeof(expected)) == 0,
          "file matches all runtime slot images, Apple ROM and zero-filled regions at their physical offsets");
    return true;
}

static void verify_blank_bank7_startup(void)
{
    unsigned mismatches = 0;
    uint32_t first_mismatch = 0;
    uint8_t actual = 0;
    for (uint32_t offset = 0; offset < 0x10000u; ++offset) {
        const bool inspected = memory_controller_inspect_physical(0x70000u + offset,
                                                                  &actual);
        if (!inspected || actual != 0xA0) {
            if (mismatches == 0) first_mismatch = offset;
            ++mismatches;
        }
    }
    check(mismatches == 0,
          "memory-controller startup leaves all 64 KiB of physical bank 7 at the poison pattern");
    if (mismatches != 0) {
        std::printf("Unexpected startup bank-7 data: %u bytes; first offset $%04X got $%02X expected $A0\n",
                    mismatches, first_mismatch, actual);
    }
}

static uint8_t bank7_pattern_for_offset(uint32_t offset)
{
    uint32_t cpu_address = offset;
    if (offset >= 0xC000u && offset <= 0xCFFFu)
        cpu_address += 0x1000u; // LC bank 1 reaches physical $7C000-$7CFFF via $D000-$DFFF.
    return static_cast<uint8_t>((cpu_address & 0xFFu) ^ (cpu_address >> 8));
}

static void test_single_sram_bank7_cpu_writer(cpld_data_t &cpld, cpld_mode_t mode)
{
    const char *source[] = {
        "emulator/onboard/verification/fixtures/single_sram_bank7_write.asm"
    };
    std::array<uint8_t, 0x1000> program{};
    const int assembled = assembler_to_mem(source, 1, program.data(), program.size());
    check(assembled == Asm_NoError,
          "embedded XA assembles the directed full-bank CPU writer");
    if (assembled != Asm_NoError) return;

    reset_test_rtl(cpld);
    memory_controller_init();
    for (unsigned offset = 0; offset < program.size(); ++offset)
        (void)access(cpld, static_cast<uint16_t>(0x0800u + offset), false, program[offset]);
    mmu_controller_init();

    rtl_access_t cpu{};
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.sp.w = 0x01FF;
    cpu.regs.pc = 0x0800;

    std::vector<uint8_t> observed(0x10000u, 0);
    unsigned observed_unique = 0;
    unsigned physical_writes = 0;
    unsigned invalid_bank7_write_pins = 0;
    unsigned outside_bank7_writes = 0;
    unsigned forbidden_write_attempts = 0;
    unsigned handoff_writes = 0;
    unsigned post_handoff_bank7_writes = 0;
    unsigned boot_vector_reads = 0;
    unsigned boot_vector_drive_ok = 0;
    unsigned steps = 0;
    bool done = false;
    uint8_t marker = 0;
    for (; steps < 1800000u; ++steps) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        const cpld_model_MMU_t &bus = cpld.MMU;
        const bool completed_write = bus.cpu_bus_valid && !bus.cpu_rw &&
                                     bus.cpu_write_cycle_valid &&
                                     bus.cpu_write_data_valid &&
                                     bus.cpu_write_terminated;
        if (completed_write && bus.cpu_write_address == 0xC046u) {
            ++handoff_writes;
            if (!bus.cpu_write_ram_en_n || !bus.cpu_write_bus_rd_n ||
                !bus.cpu_write_bus_wr_n ||
                bus.cpld_driver_valid || bus.cpld_driver_enable != 0)
                ++invalid_bank7_write_pins;
        }
        if (completed_write && bus.cpu_write_address == 0xD123u &&
            bus.cpu_write_data == 0x55u && bus.cpu_write_bus_wr_n)
            ++forbidden_write_attempts;
        if (bus.cpu_address == 0xFFFCu && bus.cpu_rw) {
            ++boot_vector_reads;
            if (bus.ram_en_n && bus.bus_rd_n && !bus.ram_driver_valid &&
                bus.cpld_driver_valid && bus.cpld_driver_enable == 0xFF &&
                bus.cpld_driver_data == 0xC0 && bus.mem_address == 0x7FFFCu &&
                !cpld.IOU.data_en_n)
                ++boot_vector_drive_ok;
        }
        if (completed_sram_write(bus)) {
            ++physical_writes;
            if (bus.cpu_write_mem_address >= 0x70000u &&
                bus.cpu_write_mem_address < 0x80000u) {
                const uint32_t offset = bus.cpu_write_mem_address - 0x70000u;
                if (!bus.cpu_write_data_valid || bus.cpu_driver_valid ||
                    bus.cpu_rw || bus.cpu_write_ram_en_n ||
                    !bus.cpu_write_bus_rd_n || bus.cpu_write_bus_wr_n ||
                    bus.cpld_driver_valid || bus.cpld_driver_enable != 0 ||
                    bus.external_driver_valid)
                    ++invalid_bank7_write_pins;
                if (!observed[offset]) {
                    observed[offset] = 1;
                    ++observed_unique;
                }
                if (handoff_writes != 0) ++post_handoff_bank7_writes;
            } else {
                ++outside_bank7_writes;
            }
        }
        (void)memory_controller_inspect_physical(0x000002FEu, &marker);
        if (marker == 0xA5u) {
            done = true;
            ++steps;
            break;
        }
    }

    check(done, "CPU writer completes all bank, boundary, protection and handoff phases");
    if (!done)
        std::printf("CPU bank-7 writer timed out after %u bus cycles at PC=$%04X marker=$%02X\n",
                    steps, static_cast<unsigned>(cpu.regs.pc), marker);
    check(observed_unique == 0x10000u,
          "real CPU WE transactions reach every distinct byte of physical SRAM bank 7");
    check(physical_writes >= 0x10000u && outside_bank7_writes <= program.size() + 16u,
          "bank test records physical WE activity and keeps writer code in MAIN");
    check(invalid_bank7_write_pins == 0,
          "every bank-7 write has SRAM CE/WE, CPU DATA ownership and no CPLD or external driver");
    check(forbidden_write_attempts == 1,
          "language-card-disabled D123 write is observed with physical SRAM WE inactive");
    check(handoff_writes == 1 && post_handoff_bank7_writes == 0,
          "C046 handoff masks its cycle and prevents subsequent writes to physical bank 7");
    check(boot_vector_reads == 1 && boot_vector_drive_ok == 1,
          "CPU still reads the synthesized Stage 0 reset vector while bank-7 bytes are written beneath it");

    static const std::pair<uint32_t, uint8_t> boundaries[] = {
        {0x0000, 0x00}, {0x01FF, 0xFF}, {0x0200, 0x01}, {0x0FFF, 0x02},
        {0x1000, 0x04}, {0xBFFF, 0x08}, {0xC000, 0x10}, {0xCFFF, 0x20},
        {0xD000, 0x40}, {0xDFFF, 0x80}, {0xE000, 0x01}, {0xFEFF, 0x80},
        {0xFF00, 0xAA}, {0xFFFA, 0x00}, {0xFFFB, 0xFF}, {0xFFFC, 0x01},
        {0xFFFD, 0x02}, {0xFFFE, 0x04}, {0xFFFF, 0x08}
    };
    unsigned data_mismatches = 0;
    uint32_t first_bad_offset = 0;
    uint8_t first_bad_actual = 0;
    uint8_t first_bad_expected = 0;
    for (uint32_t offset = 0; offset < 0x10000u; ++offset) {
        uint8_t actual = 0;
        const bool inspected = memory_controller_inspect_physical(0x70000u + offset,
                                                                  &actual);
        uint8_t expected = bank7_pattern_for_offset(offset);
        for (const auto &boundary : boundaries) {
            if (boundary.first == offset) {
                expected = boundary.second;
                break;
            }
        }
        if (!inspected || actual != expected) {
            if (data_mismatches == 0) {
                first_bad_offset = offset;
                first_bad_actual = actual;
                first_bad_expected = expected;
            }
            ++data_mismatches;
        }
    }
    check(data_mismatches == 0,
          "independent SRAM inspection confirms address-specific and boundary patterns across all 64 KiB");
    if (data_mismatches != 0)
        std::printf("CPU bank-7 data mismatch: %u bytes; first $%04X got $%02X expected $%02X\n",
                    data_mismatches, first_bad_offset, first_bad_actual,
                    first_bad_expected);

    uint8_t value = 0;
    check(memory_controller_inspect_physical(0x001D123u, &value) && value == 0xAA,
          "after C046, AUX6 bank-2 LC write aliases to physical AUX0");
    check(memory_controller_inspect_physical(0x0010200u, &value) && value == 0xBB,
          "after C046, AUX6 ordinary RAM write aliases to physical AUX0");
    check(memory_controller_inspect_physical(0x0010201u, &value) && value == 0xCC,
          "after C046, AUX7 ordinary RAM write aliases to physical AUX0");
    check(memory_controller_inspect_physical(0x000002FEu, &value) && value == 0xA5,
          "CPU completion marker is stored in MAIN after the bank-7 handoff");

    std::printf("V3 CPU bank-7 writer mode=%s: %u bus cycles, %u physical writes, %u/%u unique bank bytes, %u pattern mismatches\n",
                mode == CPLD_MODE_INTEGRATED ? "integrated" : "desktop", steps,
                physical_writes, observed_unique, 0x10000u, data_mismatches);
    (void)access(cpld, 0xC008, false); // Keep the next mode's reset at MAIN zero page.
    reset_test_rtl(cpld);
    memory_controller_init();
}

static void test_common_core(cpld_data_t &cpld, cpld_mode_t mode, const uint8_t *bytes)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    rtl_model_reset(&cpld, mode);
    memory_controller_init();
    mmu_controller_init();
    check(test_rom_bank_fixture::write_bank7(cpld) &&
          test_rom_bank_fixture::matches_canonical_image(),
          "isolated legacy ROM fixture writes canonical bytes through CPU/RTL/SRAM cycles");
    rtl_model_reset(&cpld, mode);
    mmu_controller_init();
    check(p_model->MODE_SEL == mode, "requested strap is applied at reset");
    test_mmu_peripheral_outputs(cpld);
    test_system_spi(cpld);
    access(cpld, 0xC046, false); // Normal ROM tests run after the POC handoff.
    check(access(cpld, 0xFFFC) == apple_rom_bin[0x7FFC] &&
          cpld.MMU.ram_en_n == FALSE && cpld.MMU.mem_address == 0x7FFFC,
          "C046 releases the direct overlay and exposes Apple reset vectors from bank 7");

    // Check the Apple runtime ROM bytes against the same exported file.
    access(cpld, 0xC007, false);
    for (unsigned cpu = 0xC100; cpu <= 0xFFFF; ++cpu) {
        expect_rom(cpld, cpu, cpu, bytes[cpu]);
    }
    expect_apple_rom(cpld, 0xC800);
    access(cpld, 0xC006, false);
    expect_apple_rom(cpld, 0xFFFC);
    expect_apple_rom(cpld, 0xFFFD);

    uint8_t rom_bank_sentinel_before = 0;
    check(memory_controller_inspect_physical(0x7FFFF, &rom_bank_sentinel_before),
          "inspect the physical ROM-bank sentinel before ordinary AUX writes");
    access(cpld, 0x0000, false, 0x5C);
    uint8_t main_zero_page_after_write = 0;
    (void)memory_controller_inspect_physical(0x00000u, &main_zero_page_after_write);
    check(cpld.MMU.cpu_write_cycle_valid && cpld.MMU.cpu_write_data_valid &&
          cpld.MMU.cpu_write_terminated && cpld.MMU.cpu_write_sram_committed &&
          !cpld.MMU.cpu_write_ram_en_n && cpld.MMU.cpu_write_bus_rd_n &&
          !cpld.MMU.cpu_write_bus_wr_n && cpld.MMU.bus_wr_n,
          "RAM write strobe is captured, committed once, and released before CPU completion");
    access(cpld, 0xC009, false); // ALTZP selects auxiliary zero page.
    access(cpld, 0x0000, false, 0xA6);
    uint8_t aux_zero_page_after_write = 0;
    (void)memory_controller_inspect_physical(0x10000u, &aux_zero_page_after_write);
    check(!cpld.MMU.ram_en_n && cpld.MMU.mem_address == 0x10000,
          "auxiliary zero-page write uses RAM address bit 16");
    check(access(cpld, 0x0000) == 0xA6 && cpld.MMU.bus_rd_n == 0 && cpld.MMU.bus_wr_n &&
          !cpld.MMU.ram_en_n &&
          cpld.MMU.mem_address == 0x10000, "auxiliary zero-page read uses RAM address bit 16");
    // The following direct strobe probes are synthetic and are no longer a
    // completed scheduler-owned CPU read, so clear the sampled-cycle marker.
    cpld.MMU.cpu_bus_valid = FALSE;
    cpld.MMU.cpu_rw = FALSE;
    check(memory_controller_access(&cpld, 0x0000, 0xFF) == 0xA6,
          "sampled BUS_RD_N controls the RAM read independently of CPU R/W");
    cpld.MMU.cpu_rw = TRUE;
    cpld.IOU.data_bus = 0xFF;
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.cpu_bus_valid = FALSE;
    check(memory_controller_access(&cpld, 0x0000, 0xFF) == 0 && access(cpld, 0x0000) == 0xA6,
          "inactive strobes block SRAM access and a deselected IOU cannot drive stale data");
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.cpu_bus_valid = FALSE;
    cpld.MMU.bus_wr_n = FALSE;
    memory_controller_access(&cpld, 0x0000, 0x3C);
    cpld.MMU.bus_wr_n = TRUE;
    check(access(cpld, 0x0000) == 0x3C,
          "sampled BUS_WR_N controls the RAM write independently of CPU R/W");
    access(cpld, 0xC008, false);
    const uint8_t main_zero_page_value = access(cpld, 0x0000);
    if (main_zero_page_value != 0x5C || cpld.MMU.mem_address != 0)
        std::printf("Main zero-page diagnostic mode=%s main-write=$%02X aux-write=$%02X read=$%02X physical=$%05X SRAM=%u\n",
                    mode == CPLD_MODE_INTEGRATED ? "integrated" : "desktop",
                    main_zero_page_after_write, aux_zero_page_after_write,
                    main_zero_page_value, cpld.MMU.mem_address, !cpld.MMU.ram_en_n);
    check(main_zero_page_value == 0x5C && !cpld.MMU.ram_en_n && cpld.MMU.mem_address == 0,
          "main zero page kept its own byte");
    uint8_t rom_bank_sentinel_after = 0;
    check(memory_controller_inspect_physical(0x7FFFF, &rom_bank_sentinel_after) &&
          rom_bank_sentinel_after == rom_bank_sentinel_before,
          "ordinary MAIN/AUX0 activity leaves physical ROM bank 7 unchanged");

    // Exercise the language card via the actual C08x soft switches.
    access(cpld, 0xC083);
    access(cpld, 0xC083);
    access(cpld, 0xD123, false, 0x5A);
    check(access(cpld, 0xD123) == 0x5A && !cpld.MMU.ram_en_n, "language card selects RAM");
    access(cpld, 0xC082);
    expect_apple_rom(cpld, 0xD123);
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.cpu_bus_valid = FALSE;
    check(memory_controller_access(&cpld, 0xD123, 0) == 0,
          "SRAM CE alone does not drive data with the shared read strobe inactive");
    cpld.MMU.bus_rd_n = FALSE;

    cpld.MMU.mem_address = RAM_MEMORY_SIZE;
    cpld.MMU.cpu_bus_valid = FALSE;
    check(expect_memory_abort(cpld, 0x0000, 0),
          "out-of-range SRAM read aborts before indexing memory");
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.bus_wr_n = FALSE;
    check(expect_memory_abort(cpld, 0x0000, 0x5A),
          "out-of-range SRAM write aborts before mutating memory");
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.bus_wr_n = TRUE;

    test_video_observer(cpld);
    test_board_service_video_observer(cpld);
    test_auxiliary_memory(cpld);
    test_single_sram_bank7_cpu_writer(cpld, mode);
    check(p_model->MODE_SEL == mode, "strap survives CPU, SPI and repeated reset cycles");
    std::printf("%s M01/M02 strap and common core: %u checks, %u failures\n",
                mode == CPLD_MODE_DESKTOP ? "Desktop" : "Integrated",
                checks - checks_before, failures - failures_before);
}

int run_boot_rom_register_tests(const char *path);
int run_production_rom_boot_tests(const char *image_root);
int run_boot_stage1_tests(const char *hex_path);

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--em0001-timing") == 0) {
        const char *trace_path = std::getenv("CPLD_EM0001_TIMING_TRACE");
        const int timing_status = run_em0001_timing_tests(trace_path);
        if (timing_status != 0) return timing_status;
        return run_em0001_production_completion_probe("both");
    }
    if (argc == 3 && std::strcmp(argv[1], "--em0001-production-probe") == 0) {
        return run_em0001_production_completion_probe(argv[2]);
    }
    if (argc == 2 && std::strcmp(argv[1], "--hw0016-timing") == 0) {
        rtl_model_init();
        return run_hw0016_timing_tests();
    }
    if (argc == 3 && std::strcmp(argv[1], "--rom-download-stream") == 0) {
        return run_rom_download_stream_host_tests(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "--rom-download") == 0) {
        rtl_model_init();
        return run_iomem_rom_download_tests(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "--boot-stage1") == 0) {
        rtl_model_init();
        return run_boot_stage1_tests(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "--boot-rom-registers") == 0) {
        rtl_model_init();
        return run_boot_rom_register_tests(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "--production-rom-boot") == 0) {
        rtl_model_init();
        return run_production_rom_boot_tests(argv[2]);
    }
    if (argc == 4 && std::strcmp(argv[1], "--integrated-cpu") == 0) {
        rtl_model_init();
        cpld_data_t cpld{};
        const int cpu_failures = run_slot7_firmware_tests(argv[2], argv[3]);
        return (cpu_failures + run_iomem_hdd_tests(&cpld, argv[2])) != 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--desktop-cpu") == 0) {
        rtl_model_init();
        return run_desktop_cpu_test(argv[2]) != 0;
    }
    if (argc != 2) {
        fprintf(stderr, "Expected a temporary ROM export path or a CPU fixture invocation\n");
        return 1;
    }

    cpld_data_t cpld{};
    rtl_model_init();
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    // Load distinct runtime firmware bytes before the physical ROM is populated.
    const unsigned offsets[] = {0x000, 0x0FF, 0x100, 0x7FF, 0x800, 0xFFE, 0xFFF};
    for (unsigned slot : compiled_slots) {
        uint8_t *buffer = rom_backing_slot_buffer(slot);
        if (!buffer) {
            fprintf(stderr, "Missing runtime ROM buffer for slot %u\n", slot);
            return 1;
        }
        for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
            buffer[offsets[i]] = 0x10 * (i + 1) + slot;
        }
    }
    memory_controller_init();
    mmu_controller_init();
    rom_backing_init();
    static uint8_t bytes[ROM_BACKING_SIZE];
    if (!read_export(argv[1], bytes)) {
        return 1;
    }
    verify_blank_bank7_startup();
    check(test_rom_bank_fixture::write_bank7(cpld) &&
          test_rom_bank_fixture::matches_canonical_image(),
          "isolated legacy ROM fixture writes canonical bytes through CPU/RTL/SRAM cycles");
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    mmu_controller_init();
    test_oscillator_scheduler(cpld);
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    mmu_controller_init();
    test_spi_mailbox(cpld);
    expect_unselected_iostb(cpld,
                            "SRAM remains deselected for IOSTB after reset with no owner");

    // Internal slot-3 ROM remains available from the Apple image.
    expect_apple_rom(cpld, 0xC300);
    expect_apple_rom(cpld, 0xC800);
    expect_apple_rom(cpld, 0xCFFF);
    expect_unselected_iostb(cpld,
                            "CFFF release leaves SRAM deselected for an unowned expansion window");
    access(cpld, 0xC00B, false);
    expect_rom(cpld, 0xC300, 0x03000, 0);
    expect_rom(cpld, 0xC3FF, 0x030FF, 0);
    expect_rom(cpld, 0xC800, 0x03800, 0);
    expect_rom(cpld, 0xCFFF, 0x03FFF, 0);
    expect_unselected_iostb(cpld,
                            "slot-3 CFFF release leaves SRAM deselected for the next C800 cycle");

    // Probe every reachable byte of the six runtime slot fixtures.
    for (unsigned slot : compiled_slots) {
        const uint16_t cpu_entry = 0xC000 + slot * 0x100;
        const uint32_t base = slot * 0x1000;
        for (uint16_t offset = 0; offset < 0x100; ++offset) {
            expect_rom(cpld, cpu_entry + offset, base + offset, bytes[base + offset]);
        }
        for (uint16_t offset = 0; offset < 0x800; ++offset) {
            const uint32_t phys = base + 0x800 + offset;
            expect_rom(cpld, 0xC800 + offset, phys, bytes[phys]);
        }
        expect_unselected_iostb(cpld,
                                "each slot's CFFF release leaves SRAM deselected for unowned IOSTB");
    }

    expect_rom(cpld, 0xC6FF, 0x060FF, bytes[0x060FF]);
    check(cpld.MMU.IOSEL_N, "integrated slot 6 keeps the generic IOSEL inactive");
    expect_rom(cpld, 0xC800, 0x06800, bytes[0x06800]);
    expect_rom(cpld, 0xC700, 0x07000, bytes[0x07000]);
    expect_rom(cpld, 0xC800, 0x07800, bytes[0x07800]);
    access(cpld, 0xCFFF, false, 0xFF);
    check(cpld.MMU.ram_en_n && cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n,
          "CFFF write releases without a selected memory cycle or write strobe");
    access(cpld, 0xD123, false, 0x55);
    check(cpld.MMU.ram_en_n && cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n,
          "ordinary system-ROM write does not reach SRAM without LC RAM write enable");
    expect_unselected_iostb(cpld,
                            "CFFF write release leaves SRAM deselected without an owner");
    access(cpld, 0xC0EC);
    check(cpld.MMU.DEVSEL_N && cpld.IOU.c0bx_n && p_model->DATA_EN_N,
          "integrated slot-6 I/O has no external select or onboard I/O responder");

    expect_rom(cpld, 0xC7FF, 0x070FF, bytes[0x070FF]);
    std::printf("Integrated legacy ROM and mailbox: %u checks, %u failures\n", checks, failures);
    test_common_core(cpld, CPLD_MODE_INTEGRATED, bytes);
    test_mailbox_isolation(cpld);
    test_common_core(cpld, CPLD_MODE_DESKTOP, bytes);
    test_mailbox_isolation(cpld);

    failures += run_peripheral_pin_tests(CPLD_MODE_INTEGRATED);
    failures += run_peripheral_pin_tests(CPLD_MODE_DESKTOP);
    failures += run_external_peripheral_tests();
    test_physical_data_bus_ownership();
    test_denied_core_side_effects();

    printf("ROM bus and shared core: %u checks; %u failures including the separate pin/fixture suites\n",
           checks, failures);
    return failures != 0;
}
