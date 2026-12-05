#include <cstdio>
#include "Vcpld_top.h"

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
    dut.PHI_0 = 0;
    dut.eval();
    const unsigned low_oe = dut.DATA__en;

    dut.PHI_0 = 1;
    dut.eval();
    const unsigned high_oe = dut.DATA__en;
    const unsigned high_data = dut.DATA__out;
    const unsigned access_n = dut.DATA_EN_N;

    dut.PHI_0 = 0;
    dut.eval();
    const unsigned release_oe = dut.DATA__en;

    const bool ok = low_oe == 0 && high_oe == expected_oe &&
                    release_oe == 0 &&
                    (expected_oe == 0 || high_data == expected_data) &&
                    (name[0] != 'I' || access_n == 0);
    if (!ok) {
        std::printf("B07 raw OE mismatch %-18s address=$%04X low=%02X high=%02X "
                    "data=%02X release=%02X DATA_EN_N=%u expected=%02X/%02X\n",
                    name, address, low_oe, high_oe, high_data, release_oe,
                    access_n, expected_oe, expected_data);
    }
    return ok;
}

int main()
{
    Vcpld_top dut;
    dut.PHI_0 = 0;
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
    dut.PHI_0 = 1;
    dut.eval();
    dut.PHI_0 = 0;
    dut.eval();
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
