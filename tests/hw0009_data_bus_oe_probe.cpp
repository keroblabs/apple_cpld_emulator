#include <cstdio>
#include <cstring>
#include "Vcpld_top.h"
#include "Vcpld_top___024root.h"

static void oscillator_cycle(Vcpld_top &dut)
{
    dut.CLK_14M = 0;
    dut.eval();
    dut.CLK_14M = 1;
    dut.eval();
}

static bool wait_phase(Vcpld_top &dut, bool high)
{
    for (unsigned cycle = 0; cycle < 14; ++cycle) {
        if (static_cast<bool>(dut.rootp->cpld_top__DOT__PHI_0) == high) return true;
        oscillator_cycle(dut);
    }
    return static_cast<bool>(dut.rootp->cpld_top__DOT__PHI_0) == high;
}

static bool wait_ph3(Vcpld_top &dut, bool high)
{
    for (unsigned cycle = 0; cycle < 14; ++cycle) {
        if (static_cast<bool>(dut.rootp->cpld_top__DOT__PH3) == high) return true;
        oscillator_cycle(dut);
    }
    return static_cast<bool>(dut.rootp->cpld_top__DOT__PH3) == high;
}

static bool sample(Vcpld_top &dut, unsigned mode, unsigned address,
                   bool read, bool reset_n, bool dma_n,
                   unsigned expected_oe, unsigned expected_data,
                   const char *name)
{
    dut.MODE_SEL = mode;
    dut.RESET = reset_n;
    dut.DMA_N = dma_n;
    dut.ADDR = address;
    dut.CPU_RW = read;
    dut.DATA = 0;
    (void)wait_phase(dut, false);
    (void)wait_ph3(dut, false);
    dut.eval();
    const unsigned low_oe = dut.DATA__en;

    const bool reached_high = wait_phase(dut, true);
    const bool reached_read_phase = wait_ph3(dut, true);
    const unsigned high_oe = dut.DATA__en;
    const unsigned high_data = dut.DATA__out;
    const unsigned access_n = dut.DATA_EN_N;

    const bool reached_fall = wait_phase(dut, false);
    dut.eval();
    const unsigned tail_oe = dut.DATA__en;
    const bool reached_release = wait_ph3(dut, false);
    dut.eval();
    const unsigned release_oe = dut.DATA__en;

    const bool ok = low_oe == 0 && high_oe == expected_oe &&
                    reached_high && reached_read_phase && reached_fall &&
                    tail_oe == expected_oe && reached_release &&
                    release_oe == 0 &&
                    (expected_oe == 0 || high_data == expected_data) &&
                    (std::strcmp(name, "IOU zero read") != 0 || access_n == 0);
    if (!ok) {
        std::printf("B07 raw OE mismatch %-18s address=$%04X low=%02X high=%02X "
                    "data=%02X tail=%02X release=%02X DATA_EN_N=%u expected=%02X/%02X\n",
                    name, address, low_oe, high_oe, high_data, tail_oe, release_oe,
                    access_n, expected_oe, expected_data);
    }
    return ok;
}

int main()
{
    Vcpld_top dut;
    dut.CLK_14M = 0;
    dut.RESET = 0;
    dut.DMA_N = 1;
    dut.CPU_RW = 1;
    dut.MODE_SEL = 1;
    dut.ADDR = 0xFFFF;
    dut.DATA = 0;
    dut.spi_cs = 1;
    dut.spi_clk = 0;
    dut.spi_mosi = 0;
    dut.VIDEO_VLB = 0;
    dut.CAS_IN = 0;
    dut.eval();
    for (unsigned cycle = 0; cycle < 56; ++cycle) oscillator_cycle(dut);
    dut.RESET = 1;
    dut.eval();

    unsigned failures = 0;
    failures += !sample(dut, 1, 0x0200, true, true, true, 0, 0, "unowned read");
    failures += !sample(dut, 1, 0x0200, false, true, true, 0, 0, "CPU write");
    failures += !sample(dut, 1, 0xD000, true, true, true, 0, 0, "SRAM ROM read");
    failures += !sample(dut, 1, 0xC000, true, true, true, 0xFF, 0, "IOU zero read");
    failures += !sample(dut, 1, 0xC0F1, false, true, true, 0, 0, "IOU mailbox write");
    failures += !sample(dut, 1, 0xC073, false, true, true, 0, 0, "C073 write");
    failures += !sample(dut, 1, 0xC000, true, false, true, 0, 0, "reset read");
    failures += !sample(dut, 1, 0xC000, true, true, false, 0, 0, "DMA-denied read");
    failures += !sample(dut, 0, 0xC400, true, true, true, 0, 0, "external ROM read");
    failures += !sample(dut, 0, 0xC800, true, true, true, 0, 0, "unowned IOSTB read");

    std::printf("raw split-inout probe: %u failures\n", failures);
    if (failures != 0 && dut.CPU_RW) {
        std::puts("B07 mutation detected: actual CPLD output-enable violates the pin contract");
    }
    return failures ? 1 : 0;
}
