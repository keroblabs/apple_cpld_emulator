#include <cstdio>

#include "external_card_fixture.h"
#include "rtl_interface.h"
#include "apple2rom.h"
#include "board_service.h"
#include "memory_controller.h"
#include "rom_backing.h"

namespace {
unsigned rom_reads;

void trace_rom(uint32_t, uint32_t, int, uint8_t, int)
{
    ++rom_reads;
}

struct FixtureTests {
    cpld_mode_t mode;
    cpld_data_t cpld;
    unsigned checks = 0;
    unsigned failures = 0;

    explicit FixtureTests(cpld_mode_t mode) : mode(mode)
    {
        rtl_model_reset(&cpld, mode);
        access(0xC006, false);
        access(0xC00A, false);
    }

    uint8_t access(uint16_t address, bool read = true, uint8_t data = 0,
                   const slot_bus_device_t *device = nullptr)
    {
        rtl_model_iterate(address, read, data, &cpld.MMU, &cpld.IOU);
        uint8_t byte;
        if (device && board_service_external_access(&cpld, device, &byte)) return byte;
        return memory_controller_access(&cpld, address, read, data);
    }

    void check(bool ok, const char *message)
    {
        ++checks;
        if (!ok) {
            ++failures;
            std::printf("FAIL %s $%04X %s\n", name(), (unsigned)cpld.MMU.cpu_address, message);
        }
    }

    const char *name() const { return mode == CPLD_MODE_INTEGRATED ? "Integrated" : "Desktop"; }

    void report(const char *group) const
    {
        std::printf("%s %s: %u checks, %u failures\n", name(), group, checks, failures);
    }
};

unsigned test_registers(cpld_mode_t mode)
{
    const bool desktop = mode == CPLD_MODE_DESKTOP;
    ExternalCardBusFixture bus{1, 2, 4, 5, 6, 7};
    const auto device = bus.device();
    FixtureTests test(mode);
    for (unsigned slot : {1, 2, 3, 4, 5, 6, 7}) {
        const bool granted = desktop || slot == 3;
        FixtureRegisters &io = slot == 3 ? bus.a2vga : bus.card(slot).io;
        const uint16_t window = 0xC080 + slot * 0x10;
        for (uint8_t offset = 0; offset < 16; ++offset) {
            const uint16_t address = window + offset;
            const uint8_t value = offset & 1 ? 0xFF : 0;
            const unsigned before_read = io.reads;
            const unsigned before_write = io.writes;
            const unsigned before_rom = rom_reads;
            test.access(address, false, value, &device);
            test.check(bus.last_driver == 0 && io.reads == before_read &&
                       io.writes == before_write + granted,
                       "DEVSEL write has exactly one granted side effect");
            const uint8_t byte = test.access(address, true, 0, &device);
            test.check(bus.last_driver == (granted ? slot : 0) &&
                       (!granted || byte == value) && io.reads == before_read + granted &&
                       io.writes == before_write + granted && rom_reads == before_rom,
                       "DEVSEL read identifies the driver and changes only its read counter");
        }
    }
    test.report("M03 fixture register I/O");
    return test.failures;
}

unsigned test_slot_rom(cpld_mode_t mode)
{
    const bool desktop = mode == CPLD_MODE_DESKTOP;
    ExternalCardBusFixture bus{1, 4, 5, 6, 7}; // Slot 2 is empty.
    const auto device = bus.device();
    FixtureTests test(mode);

    for (unsigned slot : {1, 4, 5, 6, 7}) {
        const uint16_t window = 0xC000 + slot * 0x100;
        const unsigned before = rom_reads;
        const uint8_t byte = test.access(window, true, 0, &device);
        test.check(desktop ? (bus.last_driver == slot && byte == (0x80 | slot) && rom_reads == before)
                           : (bus.last_driver == 0 && byte == (0x10 | slot) && rom_reads == before + 1),
                   "onboard and card-local ROM images supply distinct bytes");
        test.access(0xCFFF, false, 0, &device);
    }
    const unsigned before_empty = rom_reads;
    test.access(0xC200, true, 0, &device);
    test.check(bus.last_driver == 0 && rom_reads == before_empty + !desktop &&
               test.cpld.MMU.IOSEL_N == !desktop, "empty slot 2 has no external ROM driver");
    test.access(0xC0A0, true, 0, &device);
    test.check(bus.last_driver == 0 && test.cpld.MMU.DEVSEL_N == !desktop,
               "empty slot 2 has no external I/O driver");

    for (uint16_t address : {0xC300, 0xC3FF, 0xC800}) {
        const unsigned before = rom_reads;
        const uint8_t byte = test.access(address, true, 0, &device);
        test.check(bus.last_driver == 0 && byte == apple_rom_bin[address - 0x8000] &&
                   rom_reads == before + 1, "internal C3 and C800 supply Apple ROM");
    }
    test.access(0xC007, false);
    const unsigned before_c6 = rom_reads;
    const uint8_t c6 = test.access(0xC600, true, 0, &device);
    test.check(bus.last_driver == 0 && c6 == apple_rom_bin[0x4600] && rom_reads == before_c6 + 1,
               "INTCXROM supplies the Apple C6xx byte in either mode");
    test.access(0xC600, false, 0xFF, &device);
    test.check(bus.card(6).slot_entries == (desktop ? 1u : 0u) && rom_reads == before_c6 + 1 &&
               test.cpld.MMU.IOSEL_N && test.cpld.MMU.rom_en_n,
               "overridden C6xx writes select neither flash nor the card");
    test.report("M04 fixture slot ROM and overrides");
    return test.failures;
}

unsigned test_expansion_rom()
{
    ExternalCardBusFixture bus{4, 6, 7};
    const auto device = bus.device();
    FixtureTests test(CPLD_MODE_DESKTOP);
    auto no_driver = [&](uint16_t address, const char *message) {
        const unsigned before = rom_reads;
        test.access(address, true, 0, &device);
        test.check(bus.last_driver == 0 && rom_reads == before && !test.cpld.MMU.IOSTB_N,
                   message);
    };
    auto card_read = [&](uint16_t address, unsigned slot, uint8_t expected) {
        const unsigned before = rom_reads;
        const auto byte = test.access(address, true, 0, &device);
        test.check(bus.last_driver == slot && byte == expected && rom_reads == before &&
                   !test.cpld.MMU.IOSTB_N, "card-local expansion driver and byte");
    };

    no_driver(0xC800, "unowned IOSTB asserts without a driver after reset");
    test.access(0xC00B, false);
    test.access(0xC3FF, true, 0, &device);
    test.check(bus.last_driver == 0 && test.cpld.MMU.rom_en_n && test.cpld.MMU.IOSEL_N,
               "peripheral C3 request selects no device");
    no_driver(0xC800, "peripheral C3 entry does not give a card C800 ownership");
    test.access(0xC00A, false);

    for (unsigned slot : {4, 6, 7}) {
        const uint16_t window = 0xC000 + slot * 0x100;
        test.access(window, false, 0xFF, &device);
        test.check(bus.last_driver == 0 && bus.card(slot).expansion_enabled,
                   "card observes its IOSEL write and claims expansion space without driving");
        card_read(0xC800, slot, 0xF0 | slot);
        card_read(0xC800, slot, 0xF0 | slot);
        card_read(0xC801, slot, 0x00);
        card_read(0xCFFF, slot, 0xA0 | slot);
        no_driver(0xC800, "CFFF serves the final byte and releases the card for the next cycle");
        test.access(window, true, 0, &device);
        test.access(0xCFFF, false, 0xFF, &device);
        no_driver(0xC800, "CFFF write releases the selected card");
    }

    test.access(0xC400, true, 0, &device);
    test.access(0xC007, false);
    const auto internal = test.access(0xC800, true, 0, &device);
    test.check(internal == apple_rom_bin[0x4800] && bus.last_driver == 0 &&
               bus.card(4).expansion_enabled, "INTCXROM overrides a locally enabled card");
    test.access(0xC006, false);
    card_read(0xC800, 4, 0xF4);
    test.access(0xC300, true, 0, &device);
    const auto internal_last = test.access(0xCFFF, true, 0, &device);
    test.check(internal_last == apple_rom_bin[0x4FFF] && bus.last_driver == 0 &&
               !bus.card(4).expansion_enabled, "card observes CFFF release even under internal C3 override");
    no_driver(0xC800, "internal CFFF releases both mappings");
    test.access(0xC600, true, 0, &device);
    test.access(0xC007, false);
    test.access(0xCFFF, false, 0, &device);
    test.access(0xC006, false);
    no_driver(0xC800, "CFFF write clears the card latch even with INTCXROM on");
    test.report("M05 fixture expansion ownership");
    return test.failures;
}

unsigned test_denied_cycles(cpld_mode_t mode)
{
    ExternalCardBusFixture bus{4, 6, 7};
    const auto device = bus.device();
    FixtureTests test(mode);
    const bool desktop = mode == CPLD_MODE_DESKTOP;
    test.access(0xC400, true, 0, &device);
    for (bool dma_denied : {true, false}) {
        p_model->RESET = dma_denied;
        p_model->DMA_N = !dma_denied;
        for (uint16_t address : {0xC0B3, 0xC0E1, 0xC0F1, 0xC0F2, 0xC0F3,
                                 0xC600, 0xC800, 0xCFFF}) {
            for (bool read : {false, true}) {
                test.access(address, read, 0xFF, &device);
                test.check(!test.cpld.MMU.cpu_bus_valid && test.cpld.IOU.data_en_n &&
                           bus.last_driver == 0 && bus.a2vga.reads == 0 && bus.a2vga.writes == 0 &&
                           bus.card(6).io.reads == 0 && bus.card(6).io.writes == 0 &&
                           bus.card(7).io.reads == 0 && bus.card(7).io.writes == 0 &&
                           bus.card(6).slot_entries == 0 && bus.card(4).expansion_reads == 0 &&
                           bus.card(4).expansion_enabled == (desktop && dma_denied),
                           "denied cycle leaves registers and expansion selection untouched except for reset release");
            }
        }
    }
    test.report("M06 denied fixture transactions");
    return test.failures;
}
}

int run_external_peripheral_tests()
{
    rom_backing_set_trace(trace_rom);
    unsigned failures = 0;
    for (auto mode : {CPLD_MODE_INTEGRATED, CPLD_MODE_DESKTOP}) {
        failures += test_registers(mode);
        failures += test_slot_rom(mode);
        failures += test_denied_cycles(mode);
    }
    failures += test_expansion_rom();
    rom_backing_set_trace(nullptr);
    return failures;
}
