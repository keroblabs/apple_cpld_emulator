// CPLD-ROM-0001/0003. Drive the combined IOU/MMU and the same scheduler,
// soft switches and memory controller used by the board.
#include <fstream>
#include <vector>
#include <cstring>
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
#ifdef swap
#undef swap
#endif
#include "rtl_model.h"
#include "rtl_interface.h"
#include "Vcpld_top___024root.h"

static unsigned checks;
static unsigned failures;
static unsigned traces;

struct Trace {
    uint32_t cpu_addr;
    uint32_t phys_addr;
    int rom_en_n;
    uint8_t data;
    int out_of_bounds;
};

static Trace last_trace;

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
int run_slot7_firmware_tests(const char *fixture_root, const char *original_image);
int run_desktop_cpu_test(const char *scenario);
int run_peripheral_pin_tests(cpld_mode_t mode);
int run_external_peripheral_tests();

static void trace_rom(uint32_t cpu_addr, uint32_t phys_addr, int rom_en_n,
                      uint8_t data, int out_of_bounds)
{
    last_trace = {cpu_addr, phys_addr, rom_en_n, data, out_of_bounds};
    ++traces;
}

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        printf("FAIL: %s\n", message);
    }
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

static uint16_t spi_exchange(cpld_data_t &cpld, uint8_t selector, uint8_t payload,
                             bool interleave_mailbox_reads = false)
{
    cpld_model_t context = {&cpld.MMU, &cpld.IOU, p_model};
    spi_slave_send_data(&context, selector, payload);

    for (unsigned cycle = 0; cycle < 64 && !spi_slave_is_done(&context); ++cycle) {
        // Each dummy or mailbox access advances both the CPU PHI_0 and SPI
        // master state machines, exercising their normal shared scheduler.
        const uint16_t address = interleave_mailbox_reads && cycle % 3 == 1
                               ? 0xC0F3 : 0x0200;
        access(cpld, address);
    }

    check(spi_slave_is_done(&context), "13-bit SPI transfer completes under concurrent PHI_0");
    return spi_slave_get_received_data(&context);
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
    const bool memory_idle = cpld.MMU.ram_en_n && cpld.MMU.rom_en_n &&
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
    cpld.IOU.data_bus = 0xFF;
    check(!cpld.IOU.data_en_n && memory_controller_access(&cpld, 0xC0F1, 0xB6) == 0,
          "IOU select on a mailbox write does not return stale IOU data");
    expect_iou_read(cpld, 0xC0F1, 0x80); // Apple-write pending.
    const uint16_t apple_byte = spi_exchange(cpld, 0, 0);
    check((apple_byte & 0xFF) == 0xB6 && ((apple_byte >> 8) & 0x07) == 1,
          "SPI selector 0 consumes the Apple byte and returns its pending flag");
    expect_iou_read(cpld, 0xC0F1, 0); // Selector 0 clears Apple-write pending.

    spi_exchange(cpld, 1, 0x69);
    expect_iou_read(cpld, 0xC0F3, 0x80); // Selector 1 sets Apple-read pending.
    expect_iou_read(cpld, 0xC0F2, 0x69); // Consume the reply byte.
    expect_iou_read(cpld, 0xC0F3, 0); // Reading the reply clears Apple-read pending.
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
    const bool cpu_write_owned = cpld.MMU.cpu_driver_valid &&
                                 cpld.MMU.cpu_driver_data == 0x3C &&
                                 !cpld.MMU.cpld_driver_valid;
    const uint8_t ram_readback = access(cpld, 0x0201);
    check(ram_read_owned && cpu_write_owned && ram_readback == 0x3C &&
          cpld.MMU.ram_driver_valid && !cpld.MMU.cpld_driver_valid,
          "B04 back-to-back SRAM read-to-CPU-write-to-SRAM-read ownership and data");
    (void)access(cpld, 0xD000);
    check(!cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B01 flash read leaves the CPLD output high-Z");
    const bool first_rom_driver = cpld.MMU.rom_driver_valid &&
                                  !cpld.MMU.cpld_driver_valid;
    (void)access(cpld, 0xC0F2);
    const bool middle_iou_driver = cpld.MMU.cpld_driver_valid &&
                                  cpld.MMU.cpld_driver_enable == 0xFF &&
                                  !cpld.MMU.rom_driver_valid;
    (void)access(cpld, 0xD000);
    check(first_rom_driver && middle_iou_driver && cpld.MMU.rom_driver_valid &&
          !cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B04 back-to-back flash-to-IOU-to-flash reads transfer exclusive DATA ownership");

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
    rtl->PHI_0 = FALSE;
    rtl->eval();
    const bool low_z = rtl->DATA__en == 0;
    rtl->PHI_0 = TRUE;
    rtl->eval();
    const bool high_drive = rtl->DATA__en == 0xFF && rtl->DATA__out == 0xFF;
    rtl->PHI_0 = FALSE;
    rtl->eval();
    const bool release_z = rtl->DATA__en == 0;
    check(low_z && high_drive && release_z,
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
    const unsigned before_dma_flash = traces;
    p_model->DMA_N = FALSE;
    (void)access(cpld, 0x0200, false, 0x5A);
    (void)access(cpld, 0xD000);
    p_model->DMA_N = TRUE;
    check(access(cpld, 0x0200) == 0xA5 && traces == before_dma_flash,
          "B05 DMA-denied RAM write and flash read have no memory or ROM side effects");

    const unsigned before_reset_flash = traces;
    p_model->RESET = FALSE;
    (void)access(cpld, 0x0200, false, 0xC3);
    (void)access(cpld, 0xD000);
    p_model->RESET = TRUE;
    check(access(cpld, 0x0200) == 0xA5 && traces == before_reset_flash,
          "B05 reset-denied RAM write and flash read have no memory or ROM side effects");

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
           rtl.cpld_top__DOT__iomem_instance__DOT__ff_toggle_wr__DOT__pending_r == 0 &&
           rtl.cpld_top__DOT__iomem_instance__DOT__ff_toggle_rd__DOT__pending_r == 0;
}

static void test_mailbox_isolation(cpld_data_t &cpld)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    reset_test_rtl(cpld);
    if (cpld.mode == CPLD_MODE_DESKTOP) {
        check(spi_exchange(cpld, 1, 0xFF) == 0xFF && mailbox_registers_are_clear(),
              "desktop selector 1 has an inert payload and no pending flags");
        for (uint16_t addr = 0xC0F0; addr <= 0xC0FF; ++addr) {
            access(cpld, addr, false, 0xFF);
            check(cpld.IOU.data_en_n && !cpld.MMU.DEVSEL_N && mailbox_registers_are_clear(),
                  "desktop C0Fx write reaches the external pin only");
            access(cpld, addr);
            check(cpld.IOU.data_en_n && !cpld.MMU.DEVSEL_N && mailbox_registers_are_clear(),
                  "desktop C0Fx read leaves the logical IOU driver idle");
        }
        check(spi_exchange(cpld, 5, 0) == 0xFF,
              "desktop status has no mailbox flags after selector 1 and CPU C0Fx cycles");
        check(spi_exchange(cpld, 0, 0) == 0xFF && mailbox_registers_are_clear(),
              "desktop selector 0 returns inert FF without consuming a mailbox byte");
        check(spi_exchange(cpld, 5, 0) == 0xFF,
              "desktop status still has no mailbox flags after selector 0");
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
        check(spi_exchange(cpld, 0, 0) == 0x200,
              "denied writes leave the previous zero byte and Apple-write pending clear");
        check(access(cpld, 0xC0F3) == 0x80 && access(cpld, 0xC0F2) == 0xA6,
              "denied reads do not consume the pending reply");
        access(cpld, 0xC0F1, false, 0xFF);
        spi_exchange(cpld, 1, 0xFF);
        reset_test_rtl(cpld);
        check(spi_exchange(cpld, 5, 0) == 0xFF && mailbox_registers_are_clear(),
              "reset clears both pending flags after integrated traffic");
        check(spi_exchange(cpld, 0, 0) == 0 && access(cpld, 0xC0F2) == 0,
              "reset clears both mailbox data registers");
    }
    std::printf("%s M06 mailbox isolation: %u checks, %u failures\n",
                cpld.mode == CPLD_MODE_DESKTOP ? "Desktop" : "Integrated",
                checks - checks_before, failures - failures_before);
}

static bool drive_unqualified_c073_write(uint8_t value, bool reset_active,
                                         bool dma_granted)
{
    // This direct pin helper represents a deliberately rejected reset/DMA
    // cycle, so it must not submit a CPU transaction to the video observer.
    rtl_model_t *rtl = p_model;
    rtl->PHI_0 = FALSE;
    rtl->RESET = reset_active ? FALSE : TRUE;
    rtl->DMA_N = dma_granted ? TRUE : FALSE;
    rtl->ADDR = 0xC073;
    rtl->CPU_RW = FALSE;
    rtl->DATA = value;
    rtl->eval();
    rtl->PHI_0 = TRUE;
    rtl->eval();
    const bool write_strobe_inactive = rtl->BUS_WR_N != 0;
    rtl->PHI_0 = FALSE;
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

static void phase_directed_c073_write(uint8_t early_value, uint8_t valid_value)
{
    rtl_model_t *rtl = p_model;
    rtl->PHI_0 = FALSE;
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
    rtl->PHI_0 = TRUE;
    rtl->eval();
    rtl->DATA = valid_value;
    rtl->eval();
    rtl->PHI_0 = FALSE;
    rtl->eval();

    // This helper drives RTL directly for the late-data phase test, then
    // submits the same completed CPU write to the independent observer.
    mmu_controller_access(0xC073, valid_value, FALSE);
}

static void expect_unselected_iostb(cpld_data_t &cpld, const char *message)
{
    const unsigned before = traces;
    (void)access(cpld, 0xC800);
    check(cpld.MMU.rom_en_n && cpld.MMU.bus_rd_n && traces == before, message);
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

    const bool dma_strobes_inactive = drive_unqualified_c073_write(2, false, false);
    check(dma_strobes_inactive,
          "DMA-owned C073 writes leave the memory write strobe inactive");
    check(!paddle_0_is_active(cpld),
          "DMA-owned C073 writes do not start the paddle timer from idle");

    (void)access(cpld, 0xC003, false); // RAMRD -> AUX
    (void)access(cpld, 0xBFFF);
    check(cpld.MMU.mem_address == 0x1BFFFu,
          "DMA-owned C073 write leaves the reset-selected AUX bank unchanged");

    const bool reset_strobes_inactive = drive_unqualified_c073_write(7, true, true);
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
    phase_directed_c073_write(2, 4);
    (void)access(cpld, 0xBFFF);
    // The former posedge capture would keep stale logical bank 2 here (bank 3
    // physically), so this assertion is a regression guard for R01.
    check(cpld.MMU.mem_address == 0x5BFFFu && cpld.MMU.ram_driver_valid &&
          !cpld.MMU.cpld_driver_valid && cpld.MMU.cpld_driver_enable == 0,
          "B04 C073 write-to-AUX read uses late data and exclusive SRAM ownership");

    // Consecutive writes use different early/late bytes; the high bits in the
    // final late byte are ignored and logical bank 7 aliases AUX0.
    phase_directed_c073_write(6, 1);
    phase_directed_c073_write(6, 0xF7);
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
    const bool dma_strobe_inactive = drive_unqualified_c073_write(2, false, false);
    const uint8_t after_dma = access(cpld, 0xBFFF);
    check(dma_strobe_inactive && cpld.MMU.mem_address == 0x6BFFFu && after_dma == 0xFD,
          "DMA-owned C073 writes neither capture nor assert BUS_WR_N");
    const bool reset_strobe_inactive = drive_unqualified_c073_write(7, true, true);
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
    const uint8_t top_byte = access(cpld, 0xFFFF);
    check(cpld.MMU.mem_address == 0x7FFFFu && top_byte == 0x7E,
          "physical bank 7 reaches SRAM address $7FFFF through the language card");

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

static void expect_rom(cpld_data_t &cpld, uint16_t cpu, uint32_t phys,
                       uint8_t byte, int rom_en_n)
{
    const unsigned previous_traces = traces;
    const uint8_t data = access(cpld, cpu);
    ++checks;
    if (data != byte || cpld.MMU.mem_address >= 0x10000 || cpld.MMU.mem_address != phys ||
        cpld.MMU.bus_rd_n || !cpld.MMU.bus_wr_n ||
        traces != previous_traces + 1 ||
        last_trace.cpu_addr != cpu || last_trace.phys_addr != phys ||
        last_trace.rom_en_n != rom_en_n || last_trace.data != byte || last_trace.out_of_bounds) {
        ++failures;
        printf("FAIL $%04X: read $%02X from $%05X (ROM_EN_N=%d, trace delta=%u); "
               "expected $%02X from $%05X (ROM_EN_N=%d)\n",
               cpu, data, cpld.MMU.mem_address, cpld.MMU.rom_en_n,
               traces - previous_traces, byte, phys, rom_en_n);
    }
}

static void expect_apple_rom(cpld_data_t &cpld, uint16_t cpu)
{
    expect_rom(cpld, cpu, cpu, apple_rom_bin[cpu - 0x8000], 0);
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

static void test_common_core(cpld_data_t &cpld, cpld_mode_t mode, const uint8_t *bytes)
{
    const unsigned checks_before = checks;
    const unsigned failures_before = failures;
    rtl_model_reset(&cpld, mode);
    memory_controller_init();
    mmu_controller_init();
    check(p_model->MODE_SEL == mode, "requested strap is applied at reset");
    test_mmu_peripheral_outputs(cpld);
    test_system_spi(cpld);

    // Check the Apple runtime ROM bytes against the same exported file.
    access(cpld, 0xC007, false);
    for (unsigned cpu = 0xC100; cpu <= 0xFFFF; ++cpu) {
        expect_rom(cpld, cpu, cpu, bytes[cpu], 0);
    }
    expect_apple_rom(cpld, 0xC800);
    access(cpld, 0xC006, false);
    expect_apple_rom(cpld, 0xFFFC);
    expect_apple_rom(cpld, 0xFFFD);

    const unsigned before_ram = traces;
    access(cpld, 0x0000, false, 0x5C);
    check(cpld.MMU.bus_rd_n && !cpld.MMU.bus_wr_n,
          "RAM write strobe is sampled and mutually exclusive");
    access(cpld, 0xC009, false); // ALTZP selects auxiliary zero page.
    access(cpld, 0x0000, false, 0xA6);
    check(!cpld.MMU.ram_en_n && cpld.MMU.rom_en_n && cpld.MMU.mem_address == 0x10000,
          "auxiliary zero-page write uses RAM address bit 16");
    check(access(cpld, 0x0000) == 0xA6 && cpld.MMU.bus_rd_n == 0 && cpld.MMU.bus_wr_n &&
          !cpld.MMU.ram_en_n && cpld.MMU.rom_en_n &&
          cpld.MMU.mem_address == 0x10000, "auxiliary zero-page read uses RAM address bit 16");
    cpld.MMU.cpu_rw = FALSE;
    check(memory_controller_access(&cpld, 0x0000, 0xFF) == 0xA6,
          "sampled BUS_RD_N controls the RAM read independently of CPU R/W");
    cpld.MMU.cpu_rw = TRUE;
    cpld.IOU.data_bus = 0xFF;
    cpld.MMU.bus_rd_n = TRUE;
    check(memory_controller_access(&cpld, 0x0000, 0xFF) == 0 && access(cpld, 0x0000) == 0xA6,
          "inactive strobes block SRAM access and a deselected IOU cannot drive stale data");
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.bus_wr_n = FALSE;
    memory_controller_access(&cpld, 0x0000, 0x3C);
    cpld.MMU.bus_wr_n = TRUE;
    check(access(cpld, 0x0000) == 0x3C,
          "sampled BUS_WR_N controls the RAM write independently of CPU R/W");
    access(cpld, 0xC008, false);
    check(access(cpld, 0x0000) == 0x5C && !cpld.MMU.ram_en_n && cpld.MMU.mem_address == 0,
          "main zero page kept its own byte");
    check(traces == before_ram && rom_backing_read(0x10000, nullptr) == 0,
          "auxiliary RAM activity leaves the reserved ROM bank untouched");

    // Exercise the language card via the actual C08x soft switches.
    access(cpld, 0xC083);
    access(cpld, 0xC083);
    access(cpld, 0xD123, false, 0x5A);
    check(access(cpld, 0xD123) == 0x5A && !cpld.MMU.ram_en_n, "language card selects RAM");
    access(cpld, 0xC082);
    expect_apple_rom(cpld, 0xD123);
    const unsigned before_idle_flash = traces;
    cpld.MMU.bus_rd_n = TRUE;
    check(memory_controller_access(&cpld, 0xD123, 0) == 0 && traces == before_idle_flash,
          "flash CE alone does not drive data with the shared read strobe inactive");
    cpld.MMU.bus_rd_n = FALSE;

    check(rom_backing_oob_count() == 0, "all RTL-generated ROM reads in bounds");
    // An invalid physical address must fail before any bad byte reaches the
    // CPU. Normal CPU ROM output keeps A18..A17 low.
    cpld.MMU.mem_address = 0x20000;
    check(expect_memory_abort(cpld, 0xD123, 0) && rom_backing_oob_count() == 0,
          "out-of-range flash read aborts before returning a byte");
    cpld.MMU.ram_en_n = FALSE;
    cpld.MMU.rom_en_n = TRUE;
    cpld.MMU.bus_rd_n = FALSE;
    cpld.MMU.bus_wr_n = TRUE;
    cpld.MMU.mem_address = RAM_MEMORY_SIZE;
    check(expect_memory_abort(cpld, 0x0000, 0),
          "out-of-range SRAM read aborts before indexing memory");
    cpld.MMU.bus_rd_n = TRUE;
    cpld.MMU.bus_wr_n = FALSE;
    check(expect_memory_abort(cpld, 0x0000, 0x5A),
          "out-of-range SRAM write aborts before mutating memory");

    test_video_observer(cpld);
    test_board_service_video_observer(cpld);
    test_auxiliary_memory(cpld);
    check(p_model->MODE_SEL == mode, "strap survives CPU, SPI and repeated reset cycles");
    std::printf("%s M01/M02 strap and common core: %u checks, %u failures\n",
                mode == CPLD_MODE_DESKTOP ? "Desktop" : "Integrated",
                checks - checks_before, failures - failures_before);
}

int run_boot_storage_poc(const char *path);

int main(int argc, char **argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--boot-storage-poc") == 0) {
        rtl_model_init();
        return run_boot_storage_poc(argv[2]);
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
    rom_backing_set_trace(trace_rom);

    static uint8_t bytes[ROM_BACKING_SIZE];
    if (!read_export(argv[1], bytes)) {
        return 1;
    }
    test_spi_mailbox(cpld);
    expect_unselected_iostb(cpld,
                            "ROM_EN_N stays inactive for IOSTB after reset with no owner");

    // Internal slot-3 ROM remains available from the Apple image.
    expect_apple_rom(cpld, 0xC300);
    expect_apple_rom(cpld, 0xC800);
    expect_apple_rom(cpld, 0xCFFF);
    expect_unselected_iostb(cpld,
                            "CFFF release disables flash CE for an unowned expansion window");
    access(cpld, 0xC00B, false);
    expect_rom(cpld, 0xC300, 0x03000, 0, 0);
    expect_rom(cpld, 0xC3FF, 0x030FF, 0, 0);
    expect_rom(cpld, 0xC800, 0x03800, 0, 0);
    expect_rom(cpld, 0xCFFF, 0x03FFF, 0, 0);
    expect_unselected_iostb(cpld,
                            "slot-3 CFFF release disables flash CE for the next C800 cycle");

    // Probe every reachable byte of the six runtime slot fixtures.
    for (unsigned slot : compiled_slots) {
        const uint16_t cpu_entry = 0xC000 + slot * 0x100;
        const uint32_t base = slot * 0x1000;
        for (uint16_t offset = 0; offset < 0x100; ++offset) {
            expect_rom(cpld, cpu_entry + offset, base + offset, bytes[base + offset], 0);
        }
        for (uint16_t offset = 0; offset < 0x800; ++offset) {
            const uint32_t phys = base + 0x800 + offset;
            expect_rom(cpld, 0xC800 + offset, phys, bytes[phys], 0);
        }
        expect_unselected_iostb(cpld,
                                "each slot's CFFF release disables unowned IOSTB flash CE");
    }

    expect_rom(cpld, 0xC6FF, 0x060FF, bytes[0x060FF], 0);
    check(cpld.MMU.IOSEL_N, "integrated slot 6 keeps the generic IOSEL inactive");
    expect_rom(cpld, 0xC800, 0x06800, bytes[0x06800], 0);
    expect_rom(cpld, 0xC700, 0x07000, bytes[0x07000], 0);
    expect_rom(cpld, 0xC800, 0x07800, bytes[0x07800], 0);
    const unsigned before_write = traces;
    access(cpld, 0xCFFF, false, 0xFF);
    check(traces == before_write && cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n,
          "CFFF write releases without a ROM read or memory write strobe");
    const unsigned before_rom_write = traces;
    access(cpld, 0xD123, false, 0x55);
    check(traces == before_rom_write && cpld.MMU.bus_rd_n && cpld.MMU.bus_wr_n,
          "ordinary system-ROM write does not reach flash");
    expect_unselected_iostb(cpld,
                            "CFFF write release leaves flash CE inactive without an owner");
    access(cpld, 0xC0EC);
    check(cpld.MMU.DEVSEL_N && cpld.IOU.c0bx_n && p_model->DATA_EN_N,
          "integrated slot-6 I/O has no external select or onboard I/O responder");

    expect_rom(cpld, 0xC7FF, 0x070FF, bytes[0x070FF], 0);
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
