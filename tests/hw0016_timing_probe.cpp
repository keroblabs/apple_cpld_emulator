#include <cstdio>
#include <cstdint>

#include "Vcpld_top.h"
#include "Vcpld_top___024root.h"

static unsigned failures;

static bool require(bool condition, const char *message)
{
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
    return condition;
}

static bool phi0(const Vcpld_top &dut)
{
    return dut.rootp->cpld_top__DOT__PHI_0 != 0;
}

static bool ph3(const Vcpld_top &dut)
{
    return dut.rootp->cpld_top__DOT__PH3 != 0;
}

static void master_rise(Vcpld_top &dut)
{
    dut.CLK_14M = 0;
    dut.eval();
    dut.CLK_14M = 1;
    dut.eval();
}

static bool wait_phase(Vcpld_top &dut, bool cpu_high, bool ph3_high)
{
    for (unsigned edge = 0; edge < 16; ++edge) {
        if (static_cast<bool>(dut.PHI2_O) == cpu_high && ph3(dut) == ph3_high)
            return true;
        master_rise(dut);
    }
    return static_cast<bool>(dut.PHI2_O) == cpu_high && ph3(dut) == ph3_high;
}

static void init(Vcpld_top &dut, unsigned mode = 1)
{
    dut.CLK_14M = 0;
    dut.RESET = 0;
    dut.DMA_N = 1;
    dut.CPU_RW = 1;
    dut.MODE_SEL = mode;
    dut.ADDR = 0xFFFF;
    dut.DATA = 0;
    dut.spi_cs = 1;
    dut.spi_clk = 0;
    dut.spi_mosi = 0;
    dut.VIDEO_VLB = 0;
    dut.CAS_IN = 0;
    dut.eval();
    for (unsigned edge = 0; edge < 56; ++edge)
        master_rise(dut);
    dut.RESET = 1;
    dut.eval();
    require(wait_phase(dut, false, false), "reset leaves PHI2 and PH3 low before a directed access");
}

static void begin_access(Vcpld_top &dut, uint16_t address, bool read, uint8_t data = 0)
{
    require(wait_phase(dut, false, false), "access setup starts in the low phase");
    dut.ADDR = address;
    dut.CPU_RW = read;
    dut.DATA = data;
    dut.eval();
}

static void test_sram_read_gate(Vcpld_top &dut)
{
    init(dut);
    begin_access(dut, 0x0200, true);
    require(wait_phase(dut, true, false), "SRAM PHI2_O rising edge reached");
    require(dut.BUS_RD_N && dut.BUS_WR_N,
            "SRAM read enable waits until the delayed PH3 rising edge");
    master_rise(dut);
    require(ph3(dut) && !dut.BUS_RD_N && dut.RAM_EN_N == 0 && dut.BUS_WR_N,
            "selected SRAM read becomes active with PH3");
    require(wait_phase(dut, false, true), "SRAM PHI2_O falling edge reached while PH3 remains high");
    require(!dut.BUS_RD_N && dut.BUS_WR_N,
            "SRAM read enable remains active through the PH3 tail");
    master_rise(dut);
    require(!ph3(dut) && dut.BUS_RD_N && dut.BUS_WR_N,
            "SRAM read strobes release when PH3 falls");
}

static void test_sram_write_gate(Vcpld_top &dut)
{
    init(dut);
    begin_access(dut, 0x0200, false, 0xA5);
    require(wait_phase(dut, true, false), "SRAM write PHI2_O rising edge reached");
    require(!dut.BUS_WR_N && dut.BUS_RD_N && dut.DATA__en == 0,
            "SRAM WE asserts inside PHI2 while the CPLD releases DATA");
    require(wait_phase(dut, false, true), "SRAM write PHI2_O falling edge reached");
    require(dut.BUS_WR_N && dut.BUS_RD_N,
            "SRAM WE terminates at PHI2_O fall and never extends into PH3");
    master_rise(dut);
    require(!ph3(dut) && dut.BUS_WR_N,
            "SRAM WE stays inactive after PH3 falls");
}

static void test_cpld_read_gate(Vcpld_top &dut, uint16_t address, const char *label)
{
    init(dut);
    begin_access(dut, address, true);
    require(wait_phase(dut, true, false), "CPLD read reaches PHI2_O rising before PH3");
    require(dut.DATA_EN_N == 0 && dut.DATA__en == 0,
            "logical read selection does not drive DATA before PH3");
    master_rise(dut);
    require(ph3(dut) && dut.DATA__en == 0xFF,
            label);
    require(wait_phase(dut, false, true), "CPLD read reaches PHI2_O fall while PH3 remains high");
    require(dut.DATA__en == 0xFF,
            "CPLD read data remains enabled through the PH3 tail");
    master_rise(dut);
    require(!ph3(dut) && dut.DATA__en == 0,
            "CPLD DATA driver releases when PH3 falls");
}

static void test_iomem_late_capture(Vcpld_top &dut, uint8_t published)
{
    init(dut);
    const uint8_t poison = static_cast<uint8_t>(~published);
    begin_access(dut, 0xC0F1, false, poison);
    require(wait_phase(dut, true, false), "IOMEM write reaches PHI2_O rising edge");
    require(dut.rootp->cpld_top__DOT__iomem_instance__DOT__reg_out_r == 0,
            "IOMEM ignores the CPU write byte at PHI2_O rise");
    master_rise(dut);
    require(dut.rootp->cpld_top__DOT__iomem_instance__DOT__reg_out_r == 0,
            "IOMEM does not capture the poison byte at +T");
    dut.DATA = published;
    dut.eval();
    require(dut.rootp->cpld_top__DOT__iomem_instance__DOT__reg_out_r == 0,
            "CPU write publication settles without creating a clock edge");
    master_rise(dut);
    require(dut.rootp->cpld_top__DOT__iomem_instance__DOT__reg_out_r == published,
            "IOMEM captures the published 00/FF byte at +2T");
}

static void test_cfff_hold(Vcpld_top &dut)
{
    init(dut);
    begin_access(dut, 0xC400, true);
    require(wait_phase(dut, true, false), "slot 4 Cnxx transaction rises");
    master_rise(dut);
    require(wait_phase(dut, false, true), "slot 4 Cnxx transaction falls with PH3 high");
    master_rise(dut);
    require(wait_phase(dut, false, false), "slot 4 Cnxx transaction finishes at PH3 fall");

    begin_access(dut, 0xCFFF, true);
    require(wait_phase(dut, true, false), "CFFF transaction rises");
    master_rise(dut);
    require(ph3(dut) && dut.RAM_EN_N == 0 && !dut.BUS_RD_N,
            "CFFF keeps the previous integrated slot ROM mapped in PH3");
    require(wait_phase(dut, false, true), "CFFF reaches PHI2_O fall with the old mapping");
    require(dut.RAM_EN_N == 0 && !dut.BUS_RD_N,
            "CFFF retains read ownership after PHI2_O falls until the sample boundary");
    master_rise(dut);
    require(!ph3(dut) && dut.RAM_EN_N && dut.BUS_RD_N,
            "CFFF retires the old mapping when PH3 falls");
}

static void test_read_side_effect_hold(Vcpld_top &dut)
{
    init(dut);
    // Let the board-reset release synchronizer finish before seeding the
    // asynchronous mailbox fixture used to test a read acknowledgement.
    for (unsigned edge = 0; edge < 3; ++edge)
        master_rise(dut);
    require(wait_phase(dut, false, false),
            "mailbox reset release finishes before the read-side-effect fixture");
    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int = 1;
    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int_cpu = 1;
    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int = 0xA5;
    begin_access(dut, 0xC0F2, true);
    require(wait_phase(dut, true, false), "IOMEM reply read reaches PHI2_O rising");
    master_rise(dut);
    const bool sample_ok = ph3(dut) && dut.DATA__en == 0xFF && dut.DATA__out == 0xA5;
    if (!sample_ok)
        std::printf("IOMEM sample state PHI2=%u PH3=%u EN=%02X OUT=%02X pending=%u/%u data=%02X\n",
                    dut.PHI2_O, ph3(dut), dut.DATA__en, dut.DATA__out,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int_cpu,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_ext,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int);
    require(sample_ok,
            "IOMEM read side effect preserves the pending byte through PH3 sample");
    require(wait_phase(dut, false, true), "IOMEM reply read reaches PHI2_O fall");
    const bool hold_ok = dut.DATA__en == 0xFF && dut.DATA__out == 0xA5;
    if (!hold_ok)
        std::printf("IOMEM tail state PHI2=%u PH3=%u EN=%02X OUT=%02X pending=%u/%u data=%02X\n",
                    dut.PHI2_O, ph3(dut), dut.DATA__en, dut.DATA__out,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_int_cpu,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_pending_ext,
                    dut.rootp->cpld_top__DOT__u_spi_iface__DOT__reg_rd_data_int);
    require(hold_ok,
            "IOMEM reply remains driven until the post-PHI2 read sample");
}

int main()
{
    Vcpld_top dut;
    test_sram_read_gate(dut);
    test_sram_write_gate(dut);
    test_cpld_read_gate(dut, 0xC000, "selected IOU read enables CPLD DATA after PH3 rises");
    test_cpld_read_gate(dut, 0xFFC0, "Stage 0 ROM enables CPLD DATA after PH3 rises");
    test_iomem_late_capture(dut, 0x00);
    test_iomem_late_capture(dut, 0xFF);
    test_cfff_hold(dut);
    test_read_side_effect_hold(dut);
    std::printf("HW-0016 raw pin timing probe: %u failures\n", failures);
    return failures == 0 ? 0 : 1;
}
