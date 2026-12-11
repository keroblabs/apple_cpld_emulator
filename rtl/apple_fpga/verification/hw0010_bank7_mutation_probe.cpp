#include <cstdio>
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

struct BusSample {
    unsigned physical_address;
    unsigned ram_en_n;
    unsigned bus_rd_n;
    unsigned bus_wr_n;
};

static BusSample cycle(Vcpld_top &dut, unsigned address, bool read,
                       unsigned data = 0xFF)
{
    dut.ADDR = address;
    dut.CPU_RW = read;
    dut.DATA = data;
    (void)wait_phase(dut, false);
    dut.eval();
    (void)wait_phase(dut, true);
    const BusSample sample = {
        (static_cast<unsigned>(dut.MEM_ADDR_OUT) << 8) | (address & 0xFF),
        static_cast<unsigned>(dut.RAM_EN_N),
        static_cast<unsigned>(dut.BUS_RD_N),
        static_cast<unsigned>(dut.BUS_WR_N)
    };
    (void)wait_phase(dut, false);
    dut.eval();
    return sample;
}

static void reset(Vcpld_top &dut)
{
    dut.MODE_SEL = 1;
    dut.RESET = 0;
    dut.DMA_N = 1;
    dut.CLK_14M = 0;
    dut.CPU_RW = 1;
    dut.ADDR = 0;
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
}

static bool report_write(const char *label, const BusSample &sample,
                         unsigned expected_address, bool expected_we)
{
    const bool ok = sample.physical_address == expected_address &&
                    sample.ram_en_n == 0 && sample.bus_rd_n == 1 &&
                    sample.bus_wr_n == (expected_we ? 0u : 1u);
    std::printf("%s physical=$%05X CE_N=%u RD_N=%u WE_N=%u expected=$%05X/%u %s\n",
                label, sample.physical_address, sample.ram_en_n, sample.bus_rd_n,
                sample.bus_wr_n, expected_address, expected_we ? 0u : 1u,
                ok ? "PASS" : "FAIL");
    return ok;
}

int main()
{
    Vcpld_top dut;
    reset(dut);

    (void)cycle(dut, 0xC005, false, 0); // RAMWR -> AUX.
    (void)cycle(dut, 0xC073, false, 6); // Select AUX6 during bootstrap.
    const BusSample bootstrap_write = cycle(dut, 0x0200, false, 0x5A);
    const bool bootstrap_ok = report_write("bootstrap AUX6 write", bootstrap_write,
                                           0x70200, true);

    const BusSample handoff = cycle(dut, 0xC046, false, 0x00);
    const bool handoff_ok = handoff.ram_en_n && handoff.bus_rd_n && handoff.bus_wr_n;
    std::printf("C046 handoff CE_N=%u RD_N=%u WE_N=%u %s\n",
                handoff.ram_en_n, handoff.bus_rd_n, handoff.bus_wr_n,
                handoff_ok ? "PASS" : "FAIL");

    (void)cycle(dut, 0xC073, false, 6); // Re-select the logical AUX6 alias.
    const BusSample post_boot_write = cycle(dut, 0x0201, false, 0xA5);
    const bool post_boot_ok = report_write("post-bootstrap AUX6 write",
                                           post_boot_write, 0x10201, true);
    if (!post_boot_ok && post_boot_write.physical_address >= 0x70000u &&
        post_boot_write.physical_address < 0x80000u && post_boot_write.bus_wr_n)
        std::puts("Scoped bad-alias fixture: physical bank 7 was reached, but RTL kept WE_N high");
    if (!post_boot_ok && post_boot_write.physical_address >= 0x70000u &&
        post_boot_write.physical_address < 0x80000u && !post_boot_write.bus_wr_n)
        std::puts("Scoped write-guard mutation detected: post-bootstrap bank-7 WE_N asserted");

    return bootstrap_ok && handoff_ok && post_boot_ok ? 0 : 1;
}
