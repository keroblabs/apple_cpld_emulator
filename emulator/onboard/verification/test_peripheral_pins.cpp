#include <cstdio>

#include "rtl_interface.h"

namespace {
enum Select {
    NoSelect = 0,
    Device = 1,
    A2VGA = 2,
    Slot = 4,
    Expansion = 8
};

struct PinTests {
    cpld_mode_t mode;
    cpld_model_MMU_t *mmu;
    cpld_model_IOU_t *iou;
    unsigned checks = 0;
    unsigned failures = 0;

    PinTests(cpld_mode_t value, cpld_model_MMU_t *mmu_state,
             cpld_model_IOU_t *iou_state)
        : mode(value), mmu(mmu_state), iou(iou_state) {}

    void step() { rtl_model_step_oscillator(mmu, iou); }

    bool wait_phase(bool high)
    {
        for (unsigned cycle = 0; cycle < 14; ++cycle) {
            if (static_cast<bool>(rtl_model_observe_phi0(p_model)) == high) return true;
            step();
        }
        return static_cast<bool>(rtl_model_observe_phi0(p_model)) == high;
    }

    bool wait_ph3(bool high)
    {
        for (unsigned cycle = 0; cycle < 14; ++cycle) {
            if (static_cast<bool>(rtl_model_observe_ph3(p_model)) == high) return true;
            step();
        }
        return static_cast<bool>(rtl_model_observe_ph3(p_model)) == high;
    }

    const char *name() const { return mode == CPLD_MODE_INTEGRATED ? "Integrated" : "Desktop"; }

    unsigned selects() const
    {
        return (!p_model->DEVSEL_N ? Device : 0) | (!p_model->C0BX_N ? A2VGA : 0) |
               (!p_model->IOSEL_N ? Slot : 0) | (!p_model->IOSTB_N ? Expansion : 0);
    }

    void cycle(uint16_t address, bool read, unsigned expected_select = NoSelect,
               bool sram = false, bool reset_n = true, bool dma_n = true)
    {
        p_model->RESET = reset_n;
        p_model->DMA_N = dma_n;
        (void)wait_phase(false);
        (void)wait_ph3(false);
        p_model->ADDR = address;
        p_model->CPU_RW = read;
        p_model->DATA = 0xFF;
        p_model->eval();
        const bool low_ok = selects() == NoSelect && !p_model->PHI2_O &&
                            p_model->BUS_RD_N && p_model->BUS_WR_N && p_model->DATA__en == 0;

        const bool reached_high = wait_phase(true);
        const bool reached_read_phase = !read || wait_ph3(true);
        const unsigned actual_select = selects();
        const bool actual_sram = !p_model->RAM_EN_N;
        const bool read_strobe = !p_model->BUS_RD_N;
        const bool write_strobe = !p_model->BUS_WR_N;
        const bool raw_oe_mask_valid = p_model->DATA__en == 0 || p_model->DATA__en == 0xFF;
        const bool must_be_high_z = !read || !reset_n || !dma_n || address < 0xC000 ||
                                    address >= 0xC100;
        const bool raw_oe_ok = raw_oe_mask_valid && (!must_be_high_z || p_model->DATA__en == 0);
        const bool granted = reset_n && dma_n;
        const bool expected_read = granted && read && sram;
        const bool expected_write = granted && !read && sram;
        const bool high_ok = reached_high && reached_read_phase && actual_select == expected_select &&
                             actual_sram == sram && read_strobe == expected_read &&
                             write_strobe == expected_write && p_model->PHI2_O == dma_n &&
                             raw_oe_ok;
        const uint8_t high_oe = static_cast<uint8_t>(p_model->DATA__en);

        const bool reached_fall = wait_phase(false);
        p_model->eval();
        const unsigned tail_select = (read && reset_n && dma_n) ? expected_select : NoSelect;
        const bool tail_oe_ok = p_model->DATA__en ==
                                ((read && reset_n && dma_n) ? high_oe : 0);
        const bool tail_hold_ok = reached_fall && rtl_model_observe_ph3(p_model) &&
                                  !p_model->PHI2_O &&
                                  selects() == tail_select &&
                                  p_model->BUS_RD_N == !expected_read &&
                                  p_model->BUS_WR_N && tail_oe_ok;

        const bool reached_low = wait_ph3(false);
        p_model->eval();
        const bool release_ok = selects() == NoSelect && !p_model->PHI2_O &&
                                p_model->BUS_RD_N && p_model->BUS_WR_N &&
                                p_model->DATA__en == 0 && reached_low;
        ++checks;
        if (!(low_ok && high_ok && tail_hold_ok && release_ok)) {
            ++failures;
            std::printf("FAIL %s cycle %u $%04X %s reset_n=%u dma_n=%u selects=%u/%u "
                        "sram=%u/%u rd=%u/%u wr=%u/%u OE=%02X oe_ok=%u "
                        "low/active/tail/release=%u/%u/%u/%u\n",
                        name(), checks, address, read ? "read" : "write", reset_n, dma_n,
                        actual_select, expected_select, actual_sram, sram,
                        read_strobe, expected_read, write_strobe, expected_write,
                        p_model->DATA__en, raw_oe_ok,
                        low_ok, high_ok, tail_hold_ok, release_ok);
        }
    }

    void report(const char *group) const
    {
        std::printf("%s %s: %u checks, %u failures\n", name(), group, checks, failures);
    }
};
}

int run_peripheral_pin_tests(cpld_mode_t mode)
{
    const bool integrated = mode == CPLD_MODE_INTEGRATED;
    const unsigned device = integrated ? NoSelect : Device;
    const unsigned slot = integrated ? NoSelect : Slot;
    const unsigned expansion = integrated ? NoSelect : Expansion;
    cpld_data_t cpld;

    rtl_model_reset(&cpld, mode);
    PinTests io{mode, &cpld.MMU, &cpld.IOU};
    if (!integrated) io.cycle(0xC0F0, false, NoSelect);
    for (uint16_t address = 0xC000; address < 0xC100; ++address) {
        const unsigned select = (address & 0xFFF0) == 0xC0B0 ? A2VGA :
                                (address >= 0xC090) ? device : NoSelect;
        for (bool read : {false, true}) io.cycle(address, read, select);
    }
    if (!integrated) {
        io.cycle(0xC046, false);
        for (uint16_t address = 0xC0F0; address <= 0xC0FF; ++address) {
            for (bool read : {false, true}) io.cycle(address, read, Device);
        }
    }
    io.report("M03 raw DEVSEL/C0BX");

    rtl_model_reset(&cpld, mode);
    PinTests slot_rom{mode, &cpld.MMU, &cpld.IOU};
    for (bool cx_internal : {false, true}) {
        for (bool c3_card : {false, true}) {
            slot_rom.cycle(cx_internal ? 0xC007 : 0xC006, false);
            slot_rom.cycle(c3_card ? 0xC00B : 0xC00A, false);
            for (uint16_t address = 0xC100; address < 0xC800; ++address) {
                const bool slot3 = (address & 0xFF00) == 0xC300;
                const bool apple = cx_internal || (slot3 && !c3_card);
                const unsigned select = apple || slot3 ? NoSelect : slot;
                slot_rom.cycle(address, false, select);
                slot_rom.cycle(address, true, select, apple || integrated);
            }
        }
    }
    slot_rom.report("M04 raw IOSEL");

    rtl_model_reset(&cpld, mode);
    PinTests c8{mode, &cpld.MMU, &cpld.IOU};
    // The existing C00x TTL latch retains its mapping until written. Set the
    // two switches explicitly after the preceding exhaustive override sweep.
    c8.cycle(0xC006, false);
    c8.cycle(0xC00A, false);
    c8.cycle(0xC800, true, expansion);                    // No owner after reset.
    c8.cycle(0xC007, false, NoSelect, false, true, false); // Denied INTCXROM write.
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC300, true, NoSelect, true, true, false);  // Denied C3 cannot acquire C8.
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC300, false);                             // Writes also latch C3.
    c8.cycle(0xC800, true, NoSelect, true);
    c8.cycle(0xC00B, false, NoSelect, false, true, false); // Denied SLOTC3ROM write.
    c8.cycle(0xC800, true, NoSelect, true);
    c8.cycle(0xCFFF, false, NoSelect, false, true, false); // Denied CFFF cannot release it.
    c8.cycle(0xCFFE, true, NoSelect, true);
    c8.cycle(0xC00B, false);
    c8.cycle(0xC800, true, expansion, integrated);        // Last slot still 3.
    c8.cycle(0xC00A, false);
    c8.cycle(0xCFFF, true, NoSelect, true);                // Last Apple byte, then release.
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC00B, false);
    c8.cycle(0xC300, true, NoSelect, integrated);          // Reserved slot in desktop.
    c8.cycle(0xC800, true, expansion, integrated);
    c8.cycle(0xCFFF, false, expansion);
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC600, true, slot, integrated);
    c8.cycle(0xC800, true, expansion, integrated);
    c8.cycle(0xC007, false);                              // Internal override retains owner.
    c8.cycle(0xC800, false);
    c8.cycle(0xC800, true, NoSelect, true);
    c8.cycle(0xC006, false);
    c8.cycle(0xCFFF, true, expansion, integrated);
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC700, false, slot);
    c8.cycle(0xC007, false);
    c8.cycle(0xCFFF, false);                              // Release even under override.
    c8.cycle(0xC800, true, NoSelect, true);
    c8.cycle(0xC006, false);
    c8.cycle(0xC800, true, expansion);
    c8.cycle(0xC400, true, slot, integrated);
    c8.cycle(0xC800, true, NoSelect, false, false);       // Reset clears owner; no active SRAM cycle.
    c8.cycle(0xC800, true, expansion);
    c8.report("M05 raw C800/CFFF");

    rtl_model_reset(&cpld, mode);
    PinTests grant{mode, &cpld.MMU, &cpld.IOU};
    for (uint16_t address : {0xC09F, 0xC0B0, 0xC0EC, 0xC0F1, 0xC0F2, 0xC0F3,
                             0xC400, 0xC600, 0xC800, 0xCFFF}) {
        const bool slot_page = address >= 0xC100 && address < 0xC800;
        for (bool read : {false, true}) {
            const bool sram = read && integrated && slot_page;
            grant.cycle(address, read, NoSelect, sram, false);
            grant.cycle(address, read, NoSelect, sram, true, false);
        }
    }
    if (!integrated) {
        grant.cycle(0xC046, false);
        grant.cycle(0xC0F1, false, Device);
    }
    grant.report("M06 raw reset/DMA");

    rtl_model_reset(&cpld, mode);
    PinTests mem{mode, &cpld.MMU, &cpld.IOU};
    mem.cycle(0xC046, false); // Verify ordinary physical ROM reads after POC handoff.
    const struct { bool reset_n; bool dma_n; } grants[] = {
        {true, true}, {false, true}, {true, false}
    };
    for (const auto &grant : grants) {
        for (uint16_t address : {0x0000, 0x0200, 0xBFFF, 0xD000, 0xE000, 0xFFFF}) {
            for (bool read : {false, true}) {
                const bool selected_sram = address < 0xC000 ||
                                           (read && address >= 0xD000);
                mem.cycle(address, read, NoSelect, selected_sram,
                          grant.reset_n, grant.dma_n);
            }
        }
    }

    // A language-card switch can enable RAM reads and writes independently.
    mem.cycle(0xC080, true); // RAM read enabled, write disabled.
    mem.cycle(0xD123, true, NoSelect, true);
    mem.cycle(0xD123, false);
    mem.cycle(0xC081, true); // Write armed but not yet enabled.
    mem.cycle(0xD123, false);
    mem.cycle(0xC081, true); // ROM read, RAM write enabled.
    mem.cycle(0xD123, true, NoSelect, true);
    mem.cycle(0xD123, false, NoSelect, true);
    mem.cycle(0xC083, true); // Both directions use RAM.
    mem.cycle(0xD123, true, NoSelect, true);
    mem.cycle(0xD123, false, NoSelect, true);
    mem.cycle(0xC082, true); // Back to ROM read and no write.
    mem.cycle(0xD123, true, NoSelect, true);
    mem.cycle(0xD123, false);
    mem.report("M02/M06 raw memory strobes");
    return io.failures + slot_rom.failures + c8.failures + grant.failures + mem.failures;
}
