#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include "board_service.h"
#ifdef swap
#undef swap
#endif
#include "external_card_fixture.h"
#include "memory_controller.h"
#ifdef swap
#undef swap
#endif
#include "rtl_interface.h"
#include "Vcpld_top___024root.h"

namespace {

struct TimingTest {
    unsigned checks = 0;
    unsigned failures = 0;
    std::ofstream trace;

    void check(bool condition, const char *message)
    {
        ++checks;
        if (!condition) {
            ++failures;
            std::printf("FAIL: %s\n", message);
        }
    }

    void record(const char *test, const char *event, const cpld_data_t &cpld)
    {
        if (!trace)
            return;
        const auto &mmu = cpld.MMU;
        trace << test << ',' << mmu.master_half_edge_counter << ',' << event << ','
              << static_cast<unsigned>(p_model->CLK_14M) << ','
              << static_cast<unsigned>(p_model->PHI2_O) << ','
              << static_cast<unsigned>(mmu.phi_3) << ','
              << mmu.cpu_address << ',' << static_cast<unsigned>(mmu.cpu_rw) << ','
              << p_model->ADDR << ',' << static_cast<unsigned>(p_model->CPU_RW) << ','
              << static_cast<unsigned>(p_model->DEVSEL_N) << ','
              << static_cast<unsigned>(p_model->IOSEL_N) << ','
              << static_cast<unsigned>(p_model->IOSTB_N) << ','
              << static_cast<unsigned>(p_model->C0BX_N) << ','
              << static_cast<unsigned>(mmu.cpu_driver_valid) << ','
              << static_cast<unsigned>(p_model->DATA) << ','
              << static_cast<unsigned>(p_model->DATA__en) << ','
              << static_cast<unsigned>(p_model->DATA__out) << ','
              << static_cast<unsigned>(mmu.ram_en_n) << ','
              << static_cast<unsigned>(mmu.bus_rd_n) << ','
              << static_cast<unsigned>(mmu.bus_wr_n) << ','
              << static_cast<unsigned>(mmu.cpu_bus_valid) << ','
              << static_cast<unsigned>(mmu.resolved_data_valid) << '\n';
    }

    void edge(const char *test, const char *event, cpld_data_t &cpld)
    {
        const bool_t done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
        record(test, event, cpld);
        (void)done;
    }
};

void reset(TimingTest &test, cpld_data_t &cpld, cpld_mode_t mode)
{
    rtl_model_reset(&cpld, mode);
    memory_controller_init();
    test.check(!p_model->PHI2_O, "EM-0001 timing fixture begins in PHI2_O low");
}

void begin_request(cpld_data_t &cpld, uint16_t address, bool_t read, uint8_t data)
{
    cpld_model_t context = { &cpld.MMU, &cpld.IOU, p_model };
    cpu_bus_request(&context, address, read, data);
}

bool_t step_until(TimingTest &test, const char *name, const char *event,
                  cpld_data_t &cpld, bool (*predicate)())
{
    for (unsigned edge = 0; edge < 40 && !predicate(); ++edge)
        test.edge(name, event, cpld);
    return predicate();
}

bool phi2_high() { return p_model->PHI2_O; }
bool phi2_low() { return !p_model->PHI2_O; }

slot_bus_cycle_t physical_external_cycle()
{
    return {
        .address = static_cast<uint16_t>(p_model->ADDR),
        .data = static_cast<uint8_t>(p_model->DATA),
        .is_read = p_model->CPU_RW,
        .reset_n = p_model->RESET,
        .valid = p_model->RESET && p_model->DMA_N &&
                 (p_model->CPU_RW ? rtl_model_observe_ph3(p_model)
                                  : rtl_model_observe_phi0(p_model)),
        .devsel_n = p_model->DEVSEL_N,
        .iosel_n = p_model->IOSEL_N,
        .iostb_n = p_model->IOSTB_N,
        .c0bx_n = p_model->C0BX_N
    };
}

void enter_external_read_tail(TimingTest &test, cpld_data_t &cpld,
                              uint16_t address, const char *name)
{
    begin_request(cpld, address, TRUE, 0);
    test.check(step_until(test, name, "master_edge", cpld, phi2_high),
               "external read reaches actual PHI2_O rising edge");
    test.check(step_until(test, name, "master_edge", cpld, phi2_low),
               "external read reaches PHI2_O falling edge with PH3 tail active");
    test.check(rtl_model_observe_ph3(p_model),
               "external read PH3 remains active after PHI2_O falls");
}

void test_external_selects_during_early_tail_changes(TimingTest &test)
{
    cpld_data_t cpld{};
    reset(test, cpld, CPLD_MODE_DESKTOP);
    ExternalCardBusFixture cards{1, 2, 4};
    const slot_bus_device_t device = cards.device();

    enter_external_read_tail(test, cpld, 0xC090, "early_addr_devsel");
    test.record("early_addr_devsel", "tail_before_address_change", cpld);
    test.check(!p_model->DEVSEL_N && p_model->IOSEL_N && p_model->IOSTB_N,
               "PH3 tail initially selects the slot-1 DEVSEL peripheral");
    auto cycle = physical_external_cycle();
    uint8_t data = 0;
    const bool_t original_driver = device.access(device.context, &cycle, &data);
    test.check(original_driver && cards.last_driver == 1,
               "external card fixture responds to the physical DEVSEL tail selection");

    p_model->ADDR = 0xC200;
    p_model->eval();
    test.record("early_addr_devsel", "tail_address_changes_to_slot2_io", cpld);
    test.check(p_model->ADDR == 0xC200 && p_model->CPU_RW && p_model->DEVSEL_N &&
               !p_model->IOSEL_N && p_model->IOSTB_N,
               "early live address change re-decodes DEVSEL as slot-2 IOSEL during PH3");
    cycle = physical_external_cycle();
    data = 0;
    const bool_t new_driver = device.access(device.context, &cycle, &data);
    test.check(new_driver && cards.last_driver == 2 && data == 0x82,
               "external card fixture follows the new physical address before +T/2");
    const uint64_t address_fall = cpld.MMU.last_phi2_fall_edge;
    const bool_t address_done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
    test.record("early_addr_devsel", "post_PHI2_sample_after_address_change", cpld);
    test.check(address_done && cpld.MMU.last_bus_sample_edge == address_fall + 1 &&
               cpld.MMU.cpu_address == 0xC090 && p_model->ADDR == 0xC200,
               "post-PHI2 scheduler samples after the physical peripheral address changed");

    reset(test, cpld, CPLD_MODE_DESKTOP);
    ExternalCardBusFixture expansion_cards{4};
    const slot_bus_device_t expansion_device = expansion_cards.device();
    enter_external_read_tail(test, cpld, 0xC400, "early_addr_iostb");
    test.record("early_addr_iostb", "tail_before_expansion_change", cpld);
    test.check(!p_model->IOSEL_N && p_model->IOSTB_N,
               "PH3 tail initially selects slot-4 IOSEL");
    cycle = physical_external_cycle();
    data = 0;
    const bool_t slot_driver = expansion_device.access(
        expansion_device.context, &cycle, &data);
    test.check(slot_driver && expansion_cards.last_driver == 4 && data == 0x84,
               "slot-4 external card accepts its PH3-tail IOSEL cycle");

    p_model->ADDR = 0xC800;
    p_model->eval();
    test.record("early_addr_iostb", "tail_address_changes_to_expansion_rom", cpld);
    test.check(p_model->ADDR == 0xC800 && p_model->IOSEL_N && !p_model->IOSTB_N,
               "early live address change moves the external select from IOSEL to IOSTB");
    cycle = physical_external_cycle();
    data = 0;
    const bool_t expansion_driver = expansion_device.access(
        expansion_device.context, &cycle, &data);
    test.check(expansion_driver && expansion_cards.last_driver == 4 && data == 0xF4,
               "external card fixture serves the new expansion-ROM address in the PH3 tail");
    const uint64_t expansion_fall = cpld.MMU.last_phi2_fall_edge;
    const bool_t expansion_done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
    test.record("early_addr_iostb", "post_PHI2_sample_after_expansion_change", cpld);
    test.check(expansion_done && cpld.MMU.last_bus_sample_edge == expansion_fall + 1,
               "post-PHI2 completion boundary follows the IOSEL-to-IOSTB transition");

    reset(test, cpld, CPLD_MODE_DESKTOP);
    ExternalCardBusFixture direction_cards{1};
    const slot_bus_device_t direction_device = direction_cards.device();
    enter_external_read_tail(test, cpld, 0xC090, "early_rw_devsel");
    test.record("early_rw_devsel", "tail_before_rw_change", cpld);
    test.check(!p_model->DEVSEL_N,
               "PH3 tail initially selects the external DEVSEL read");
    p_model->CPU_RW = FALSE;
    p_model->eval();
    test.record("early_rw_devsel", "tail_rw_changes_to_write", cpld);
    test.check(!p_model->CPU_RW && p_model->DEVSEL_N && p_model->IOSEL_N &&
               p_model->IOSTB_N && p_model->C0BX_N && p_model->DATA__en == 0,
               "early R/W change releases all external selects and the CPLD DATA driver");
    cycle = physical_external_cycle();
    data = 0;
    const bool_t direction_driver = direction_device.access(
        direction_device.context, &cycle, &data);
    test.check(!direction_driver && direction_cards.last_driver == 0 &&
               direction_cards.card(1).io.writes == 0,
               "external card does not drive or accept a write after the early R/W change");
    const bool_t direction_done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
    test.record("early_rw_devsel", "post_PHI2_sample_after_rw_change", cpld);
    test.check(direction_done && cpld.MMU.cpu_rw && !p_model->CPU_RW &&
               cpld.MMU.last_bus_sample_edge == cpld.MMU.last_phi2_fall_edge + 1,
               "completion trace distinguishes the held host request from changed physical R/W");
}

void test_write_publication_and_commit(TimingTest &test)
{
    cpld_data_t cpld{};
    reset(test, cpld, CPLD_MODE_INTEGRATED);
    begin_request(cpld, 0x0200, FALSE, 0x00);
    test.record("write00", "request", cpld);
    test.check(!cpld.MMU.cpu_driver_valid && !cpld.MMU.cpu_write_data_valid &&
               p_model->DATA == 0xFF,
               "EM-0001 write byte stays private while invalid DATA carries poison");

    test.check(step_until(test, "write00", "master_edge", cpld, phi2_high),
               "EM-0001 write reaches actual PHI2_O rising edge");
    const uint64_t rise = cpld.MMU.last_phi2_rise_edge;
    test.check(rise == cpld.MMU.master_half_edge_counter &&
               !cpld.MMU.cpu_driver_valid && cpld.MMU.cpu_write_publish_pending &&
               p_model->DATA == 0xFF,
               "EM-0001 write data is still invalid at PHI2_O rise");

    test.edge("write00", "master_fall_plus_half_T", cpld);
    test.check(cpld.MMU.master_half_edge_counter == rise + 1 &&
               !cpld.MMU.cpu_driver_valid && !cpld.MMU.cpu_write_data_valid &&
               p_model->DATA == 0xFF,
               "EM-0001 write data remains private through the first half period");
    test.edge("write00", "master_rise_plus_T", cpld);
    test.check(cpld.MMU.master_half_edge_counter == rise + 2 &&
               cpld.MMU.last_write_publish_edge == rise + 2 &&
               cpld.MMU.cpu_driver_valid && cpld.MMU.cpu_write_data_valid &&
               p_model->DATA == 0x00,
               "EM-0001 publishes valid CPU write data exactly one CLK_14M period after PHI2_O rise");

    test.check(step_until(test, "write00", "master_edge", cpld, phi2_low),
               "EM-0001 write reaches actual PHI2_O falling edge");
    const uint64_t fall = cpld.MMU.last_phi2_fall_edge;
    test.record("write00", "write_termination", cpld);
    test.check(cpld.MMU.cpu_write_terminated && cpld.MMU.cpu_write_data_valid &&
               cpld.MMU.cpu_write_sram_committed &&
               cpld.MMU.cpu_write_phase_started &&
               !cpld.MMU.cpu_write_phase_contention &&
               !cpld.MMU.cpu_write_phase_pin_invalid &&
               cpld.MMU.cpu_write_phase_mem_address == cpld.MMU.cpu_write_mem_address &&
               cpld.MMU.last_sram_write_commit_edge == fall &&
               cpld.MMU.sram_write_commit_count == 1 &&
               !cpld.MMU.cpu_driver_valid && p_model->DATA == 0xFF,
               "EM-0001 SRAM commits once at PHI2 write termination and releases the CPU driver");

    const bool_t done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
    test.record("write00", "post_PHI2_sample", cpld);
    uint8_t physical = 0xA5;
    const bool physical_read = memory_controller_inspect_physical(
        cpld.MMU.cpu_write_mem_address, &physical);
    test.check(done && cpld.MMU.cpu_bus_valid &&
               cpld.MMU.last_bus_sample_edge == fall + 1 &&
               cpld.MMU.last_data_capture_edge == cpld.MMU.last_bus_sample_edge &&
               cpld.MMU.cpu_write_sram_commit_count_before + 1 ==
                   cpld.MMU.sram_write_commit_count &&
               physical_read && physical == 0x00,
               "EM-0001 CPU completion sample follows write commit by half a CLK_14M period");
    board_service_validate_data_bus(&cpld);
    memory_controller_access(&cpld, 0x0200, 0);
    (void)board_service_resolve_data_bus(&cpld);
    cpld_model_t context = { &cpld.MMU, &cpld.IOU, p_model };
    memory_bus_ack(&context);

    const bool_t ff_write = rtl_model_iterate(0x0200, FALSE, 0xFF,
                                               &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    memory_controller_access(&cpld, 0x0200, 0xFF);
    uint8_t ff_physical = 0;
    const bool ff_stored = memory_controller_inspect_physical(0x0200, &ff_physical);
    const bool_t ff_read = rtl_model_iterate(0x0200, TRUE, 0,
                                              &cpld.MMU, &cpld.IOU);
    memory_controller_access(&cpld, 0x0200, 0);
    const uint8_t ff_resolved = board_service_resolve_data_bus(&cpld);
    test.check(ff_write && ff_stored && ff_physical == 0xFF && ff_read &&
               ff_resolved == 0xFF && cpld.MMU.resolved_data_valid,
               "EM-0001 valid FF read resolves through the physical SRAM driver");

    (void)rtl_model_iterate(0x0200, FALSE, 0x00, &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    memory_controller_access(&cpld, 0x0200, 0x00);
    const bool_t zero_read = rtl_model_iterate(0x0200, TRUE, 0,
                                                &cpld.MMU, &cpld.IOU);
    memory_controller_access(&cpld, 0x0200, 0);
    const uint8_t zero_resolved = board_service_resolve_data_bus(&cpld);
    test.check(zero_read && zero_resolved == 0x00 && cpld.MMU.resolved_data_valid,
               "EM-0001 valid zero read is distinct from an undriven open bus");

    reset(test, cpld, CPLD_MODE_DESKTOP);
    const bool_t open_bus_read = rtl_model_iterate(0xC800, TRUE, 0,
                                                    &cpld.MMU, &cpld.IOU);
    memory_controller_access(&cpld, 0xC800, 0);
    const uint8_t open_bus = board_service_resolve_data_bus(&cpld);
    test.check(open_bus_read && open_bus == 0 && !cpld.MMU.resolved_data_valid,
               "EM-0001 undriven open bus resolves to numeric zero with validity clear");
}

void test_post_phi2_read_sample(TimingTest &test)
{
    cpld_data_t cpld{};
    reset(test, cpld, CPLD_MODE_INTEGRATED);

    // Let the SPI mailbox reset synchronizers settle before seeding its
    // current CPU-side reply byte as the external device fixture.
    for (unsigned edge = 0; edge < 4; ++edge)
        test.edge("read_tail", "mailbox_settle", cpld);
    p_model->rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int = 1;
    p_model->rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int_cpu = 1;
    p_model->rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int = 0xA5;
    p_model->eval();

    begin_request(cpld, 0xC0F2, TRUE, 0);
    test.check(step_until(test, "read_tail", "master_edge", cpld, phi2_high),
               "EM-0001 read reaches actual PHI2_O rising edge");
    test.check(step_until(test, "read_tail", "master_edge", cpld, phi2_low),
               "EM-0001 read reaches actual PHI2_O falling edge");
    const uint64_t fall = cpld.MMU.last_phi2_fall_edge;
    const bool before_sample = p_model->PHI2_O == 0 &&
                               rtl_model_observe_ph3(p_model) &&
                               !cpld.MMU.cpu_bus_valid &&
                               cpld.MMU.last_data_capture_edge != fall &&
                               p_model->DATA__en == 0xFF &&
                               p_model->DATA__out == 0xA5;
    test.record("read_tail", "PHI2_fall_before_sample", cpld);
    test.check(before_sample,
               "EM-0001 read remains pending while the PH3 physical driver is still active");

    p_model->rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int = 0x5A;
    p_model->eval();
    test.record("read_tail", "read_source_changes_during_PH3_tail", cpld);
    test.check(p_model->DATA__out == 0x5A,
               "EM-0001 directed fixture changes the live RTL read driver after PHI2 fall");

    const bool_t done = rtl_model_step_master_edge(&cpld.MMU, &cpld.IOU);
    test.record("read_tail", "post_PHI2_master_falling_sample", cpld);
    const bool sampled_current = done && cpld.MMU.cpu_bus_valid &&
                                 cpld.MMU.last_bus_sample_edge == fall + 1 &&
                                 cpld.MMU.last_data_capture_edge ==
                                     cpld.MMU.last_bus_sample_edge &&
                                 cpld.MMU.cpld_driver_valid &&
                                 cpld.MMU.cpld_driver_data == 0x5A;
    test.check(sampled_current,
               "EM-0001 read resolves current physical DATA drivers at the post-PHI2 sample");

    board_service_validate_data_bus(&cpld);
    memory_controller_access(&cpld, 0xC0F2, 0);
    const uint8_t resolved = board_service_resolve_data_bus(&cpld);
    test.check(resolved == 0x5A && cpld.MMU.resolved_data_valid,
               "EM-0001 bus resolver returns the sampled physical byte and driver validity");
}

} // namespace

int run_em0001_timing_tests(const char *trace_path)
{
    TimingTest test;
    if (trace_path != nullptr && trace_path[0] != '\0') {
        test.trace.open(trace_path);
        test.check(static_cast<bool>(test.trace),
                   "open EM-0001 CPU bus timing trace CSV");
        if (test.trace)
            test.trace << "case,master_half_edge,event,clk_14m,phi2_o,ph3,"
                          "request_address,request_rw,pin_address,pin_rw,DEVSEL_N,IOSEL_N,"
                          "IOSTB_N,C0BX_N,"
                          "cpu_driver_valid,data_pin,cpld_oe,cpld_data,ram_en_n,bus_rd_n,"
                          "bus_wr_n,cpu_bus_valid,resolved_data_valid\n";
    }
    rtl_model_init();
    test_write_publication_and_commit(test);
    test_post_phi2_read_sample(test);
    test_external_selects_during_early_tail_changes(test);
    std::printf("EM-0001 directed CPU bus timing: %u checks, %u failures\n",
                test.checks, test.failures);
    return test.failures == 0 ? 0 : 1;
}
