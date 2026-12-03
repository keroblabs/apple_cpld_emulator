#include <cstdio>
#include <csetjmp>
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "external_card_fixture.h"
#include "rtl_interface.h"
#include "apple2rom.h"
#include "board_service.h"
#include "memory_controller.h"
#include "rom_backing.h"

namespace {
unsigned rom_reads;
sigjmp_buf invalid_bus_abort_return;
cpld_data_t invalid_write_probe_bus;

void catch_invalid_bus_abort(int)
{
    siglongjmp(invalid_bus_abort_return, 1);
}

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
        board_service_validate_data_bus(&cpld);
        if (device) {
            uint8_t byte = 0;
            (void)board_service_external_access(&cpld, device, &byte);
        }
        (void)memory_controller_access(&cpld, address, data);
        return board_service_resolve_data_bus(&cpld);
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

    test.access(0xC400, false, 0xFF, &device);
    bus.card(4).expansion_rom[0] = 0x00;
    const auto zero = test.access(0xC800, true, 0, &device);
    test.check(bus.last_driver == 4 && test.cpld.MMU.external_driver_valid && zero == 0,
               "valid external zero-byte driver is distinct from an undriven bus");
    test.access(0xCFFF, false, 0, &device);
    bus.card(4).expansion_rom[0] = 0xF4;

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

    test.access(0xC400, false, 0xFF, &device);
    const auto external_first = test.access(0xC800, true, 0, &device);
    const bool external_owner_first = bus.last_driver == 4 &&
                                      test.cpld.MMU.external_driver_valid &&
                                      !test.cpld.MMU.rom_driver_valid &&
                                      !test.cpld.MMU.cpld_driver_valid;
    test.access(0xC007, false, 0, &device);
    const auto onboard = test.access(0xC800, true, 0, &device);
    const bool onboard_owner = bus.last_driver == 0 &&
                               test.cpld.MMU.rom_driver_valid &&
                               !test.cpld.MMU.external_driver_valid &&
                               !test.cpld.MMU.cpld_driver_valid;
    test.access(0xC006, false, 0, &device);
    const auto external_again = test.access(0xC800, true, 0, &device);
    test.check(external_owner_first && external_first == 0xF4 && onboard_owner &&
               onboard == apple_rom_bin[0x4800] && bus.last_driver == 4 &&
               test.cpld.MMU.external_driver_valid && !test.cpld.MMU.rom_driver_valid &&
               !test.cpld.MMU.cpld_driver_valid && external_again == 0xF4,
               "B04 external-to-onboard-to-external reads transfer exclusive DATA ownership");
    test.access(0xCFFF, false, 0, &device);
    no_driver(0xC800, "B04 CFFF release leaves the next expansion read undriven");

    test.access(0xC600, true, 0, &device);
    test.access(0xC007, false);
    test.access(0xCFFF, false, 0, &device);
    test.access(0xC006, false);
    no_driver(0xC800, "CFFF write clears the card latch even with INTCXROM on");
    test.report("M05 fixture expansion ownership");
    return test.failures;
}

enum DriverPair {
    CPU_SRAM,
    CPU_FLASH,
    CPU_CPLD,
    CPU_EXTERNAL,
    SRAM_FLASH,
    SRAM_CPLD,
    FLASH_CPLD,
    EXTERNAL_CPLD,
    EXTERNAL_MEMORY
};

static cpld_data_t fresh_bus(void)
{
    cpld_data_t bus{};
    bus.mode = CPLD_MODE_DESKTOP;
    bus.MMU.cpu_address = 0xD123;
    bus.MMU.mem_address = 0x0D123;
    bus.MMU.reset_n = TRUE;
    bus.MMU.dma_n = TRUE;
    bus.MMU.phi_0 = TRUE;
    bus.MMU.cpu_bus_valid = TRUE;
    bus.MMU.cpu_rw = TRUE;
    bus.MMU.ram_en_n = TRUE;
    bus.MMU.rom_en_n = TRUE;
    bus.MMU.bus_rd_n = TRUE;
    bus.MMU.bus_wr_n = TRUE;
    bus.MMU.DEVSEL_N = TRUE;
    bus.MMU.IOSEL_N = TRUE;
    bus.MMU.IOSTB_N = TRUE;
    bus.IOU.c0bx_n = TRUE;
    bus.IOU.data_en_n = TRUE;
    return bus;
}

static bool validation_aborts(cpld_data_t bus)
{
    const pid_t child = fork();
    if (child == 0) {
        const struct rlimit no_core = {0, 0};
        (void)setrlimit(RLIMIT_CORE, &no_core);
        memory_controller_validate(&bus, bus.MMU.cpu_address);
        _exit(0);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child &&
           WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static bool invalid_write_does_not_mutate_sram(void)
{
    memory_controller_init();
    invalid_write_probe_bus = fresh_bus();
    cpld_data_t &bus = invalid_write_probe_bus;
    bus.MMU.ram_en_n = FALSE;
    bus.MMU.bus_wr_n = FALSE;
    bus.MMU.cpu_rw = FALSE;
    bus.MMU.cpu_driver_valid = TRUE;
    bus.MMU.cpu_driver_data = 0xA5;
    (void)memory_controller_access(&bus, bus.MMU.cpu_address, 0xA5);

    struct sigaction action{};
    struct sigaction previous{};
    action.sa_handler = catch_invalid_bus_abort;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGABRT, &action, &previous) != 0) return false;

    bus.MMU.rom_en_n = FALSE; // Invalid simultaneous CE must be rejected first.
    if (sigsetjmp(invalid_bus_abort_return, 1) == 0) {
        (void)memory_controller_access(&bus, bus.MMU.cpu_address, 0x5A);
        (void)sigaction(SIGABRT, &previous, nullptr);
        return false;
    }
    (void)sigaction(SIGABRT, &previous, nullptr);

    bus.MMU.rom_en_n = TRUE;
    bus.MMU.bus_rd_n = FALSE;
    bus.MMU.bus_wr_n = TRUE;
    bus.MMU.cpu_rw = TRUE;
    bus.MMU.cpu_driver_valid = FALSE;
    return memory_controller_access(&bus, bus.MMU.cpu_address, 0) == 0xA5;
}

static bool denied_memory_strobe_aborts_before_access(bool write_strobe)
{
    memory_controller_init();
    invalid_write_probe_bus = fresh_bus();
    cpld_data_t &bus = invalid_write_probe_bus;
    bus.MMU.ram_en_n = FALSE;
    bus.MMU.bus_wr_n = FALSE;
    bus.MMU.cpu_rw = FALSE;
    bus.MMU.cpu_driver_valid = TRUE;
    bus.MMU.cpu_driver_data = 0xA5;
    (void)memory_controller_access(&bus, bus.MMU.cpu_address, 0xA5);

    // A DMA-denied cycle with a physically asserted SRAM WE is illegal even
    // though the memory model can see a selected SRAM write transaction.
    bus.MMU.dma_n = FALSE;
    bus.MMU.cpu_bus_valid = FALSE;
    bus.MMU.cpu_driver_valid = FALSE;
    bus.MMU.bus_rd_n = write_strobe ? TRUE : FALSE;
    bus.MMU.bus_wr_n = write_strobe ? FALSE : TRUE;

    struct sigaction action{};
    struct sigaction previous{};
    action.sa_handler = catch_invalid_bus_abort;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGABRT, &action, &previous) != 0) return false;

    bool aborted = false;
    if (sigsetjmp(invalid_bus_abort_return, 1) == 0) {
        board_service_validate_data_bus(&bus);
        // This is what the board cycle would otherwise do next. An SRAM write
        // reaches WE without a CPU driver; either denied strobe must be caught
        // before the physical memory model handles the transaction.
        (void)memory_controller_access(&bus, bus.MMU.cpu_address, 0x5A);
    } else {
        aborted = true;
    }
    (void)sigaction(SIGABRT, &previous, nullptr);

    bus.MMU.dma_n = TRUE;
    bus.MMU.cpu_bus_valid = TRUE;
    bus.MMU.cpu_rw = TRUE;
    bus.MMU.cpu_driver_valid = FALSE;
    bus.MMU.bus_rd_n = FALSE;
    bus.MMU.bus_wr_n = TRUE;
    const uint8_t observed = memory_controller_access(&bus, bus.MMU.cpu_address, 0);
    return aborted && observed == 0xA5;
}

static void inject_pair(cpld_data_t &bus, DriverPair pair,
                        uint8_t cpu_value, uint8_t cpld_value,
                        uint8_t external_value)
{
    bus.MMU.cpu_driver_valid = FALSE;
    bus.MMU.ram_en_n = TRUE;
    bus.MMU.rom_en_n = TRUE;
    bus.MMU.bus_rd_n = TRUE;
    bus.MMU.bus_wr_n = TRUE;
    bus.MMU.cpld_driver_valid = FALSE;
    bus.MMU.cpld_driver_enable = 0;
    bus.MMU.external_driver_valid = FALSE;
    bus.MMU.external_driver_owner = 0;
    bus.IOU.data_en_n = TRUE;

    switch (pair) {
    case CPU_SRAM:
        bus.MMU.cpu_driver_valid = TRUE;
        bus.MMU.ram_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        break;
    case CPU_FLASH:
        bus.MMU.cpu_driver_valid = TRUE;
        bus.MMU.rom_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        break;
    case CPU_CPLD:
        bus.MMU.cpu_driver_valid = TRUE;
        bus.MMU.cpld_driver_valid = TRUE;
        bus.MMU.cpld_driver_enable = 0xFF;
        bus.IOU.data_en_n = FALSE;
        break;
    case CPU_EXTERNAL:
        bus.MMU.cpu_driver_valid = TRUE;
        bus.MMU.external_driver_valid = TRUE;
        bus.MMU.external_driver_owner = 4;
        break;
    case SRAM_FLASH:
        bus.MMU.ram_en_n = FALSE;
        bus.MMU.rom_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        break;
    case SRAM_CPLD:
        bus.MMU.ram_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        bus.MMU.cpld_driver_valid = TRUE;
        bus.MMU.cpld_driver_enable = 0xFF;
        bus.IOU.data_en_n = FALSE;
        break;
    case FLASH_CPLD:
        bus.MMU.rom_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        bus.MMU.cpld_driver_valid = TRUE;
        bus.MMU.cpld_driver_enable = 0xFF;
        bus.IOU.data_en_n = FALSE;
        break;
    case EXTERNAL_CPLD:
        bus.MMU.cpld_driver_valid = TRUE;
        bus.MMU.cpld_driver_enable = 0xFF;
        bus.IOU.data_en_n = FALSE;
        bus.MMU.external_driver_valid = TRUE;
        bus.MMU.external_driver_owner = 4;
        break;
    case EXTERNAL_MEMORY:
        bus.MMU.ram_en_n = FALSE;
        bus.MMU.bus_rd_n = FALSE;
        bus.MMU.external_driver_valid = TRUE;
        bus.MMU.external_driver_owner = 4;
        break;
    }

    bus.MMU.cpu_driver_data = cpu_value;
    bus.MMU.cpld_driver_data = cpld_value;
    bus.MMU.external_driver_data = external_value;
}

static unsigned test_driver_conflict_matrix(void)
{
    static const struct { DriverPair pair; const char *name; } pairs[] = {
        {CPU_SRAM, "CPU+SRAM"}, {CPU_FLASH, "CPU+flash"},
        {CPU_CPLD, "CPU+CPLD"}, {CPU_EXTERNAL, "CPU+external"},
        {SRAM_FLASH, "SRAM+flash"}, {SRAM_CPLD, "SRAM+CPLD"},
        {FLASH_CPLD, "flash+CPLD"}, {EXTERNAL_CPLD, "external+CPLD"},
        {EXTERNAL_MEMORY, "external+memory"}
    };
    unsigned checks = 0;
    unsigned failures = 0;
    unsigned stimulus_checks = 0;
    unsigned stimulus_failures = 0;

    for (const auto &entry : pairs) {
        for (bool same_byte : {true, false}) {
            memory_controller_init();
            cpld_data_t bus = fresh_bus();
            bus.MMU.mem_address = 0x0D123;
            const uint8_t flash_byte = rom_backing_read(bus.MMU.mem_address, nullptr);
            uint8_t ram_byte = 0;
            uint8_t cpu_byte = 0;
            uint8_t cpld_byte = 0;
            uint8_t external_byte = 0;
            uint8_t first_driver_byte = 0;
            uint8_t second_driver_byte = 0;

            switch (entry.pair) {
            case CPU_SRAM:
                cpu_byte = 0x00;
                ram_byte = same_byte ? cpu_byte : 0xFF;
                first_driver_byte = cpu_byte;
                second_driver_byte = ram_byte;
                break;
            case CPU_FLASH:
                cpu_byte = same_byte ? flash_byte : static_cast<uint8_t>(flash_byte ^ 0xFF);
                first_driver_byte = cpu_byte;
                second_driver_byte = flash_byte;
                break;
            case CPU_CPLD:
                cpu_byte = 0x00;
                cpld_byte = same_byte ? cpu_byte : 0xFF;
                first_driver_byte = cpu_byte;
                second_driver_byte = cpld_byte;
                break;
            case CPU_EXTERNAL:
                cpu_byte = 0x00;
                external_byte = same_byte ? cpu_byte : 0xFF;
                first_driver_byte = cpu_byte;
                second_driver_byte = external_byte;
                break;
            case SRAM_FLASH:
                ram_byte = same_byte ? flash_byte : static_cast<uint8_t>(flash_byte ^ 0xFF);
                first_driver_byte = ram_byte;
                second_driver_byte = flash_byte;
                break;
            case SRAM_CPLD:
                ram_byte = 0x00;
                cpld_byte = same_byte ? ram_byte : 0xFF;
                first_driver_byte = ram_byte;
                second_driver_byte = cpld_byte;
                break;
            case FLASH_CPLD:
                cpld_byte = same_byte ? flash_byte : static_cast<uint8_t>(flash_byte ^ 0xFF);
                first_driver_byte = flash_byte;
                second_driver_byte = cpld_byte;
                break;
            case EXTERNAL_CPLD:
                external_byte = 0x00;
                cpld_byte = same_byte ? external_byte : 0xFF;
                first_driver_byte = external_byte;
                second_driver_byte = cpld_byte;
                break;
            case EXTERNAL_MEMORY:
                external_byte = 0x00;
                ram_byte = same_byte ? external_byte : 0xFF;
                first_driver_byte = external_byte;
                second_driver_byte = ram_byte;
                break;
            }

            ++stimulus_checks;
            const bool relation_holds = same_byte
                                      ? first_driver_byte == second_driver_byte
                                      : first_driver_byte != second_driver_byte;
            std::printf("R03 stimuli %-14s %s: %02X/%02X%s\n", entry.name,
                        same_byte ? "same" : "different", first_driver_byte,
                        second_driver_byte, relation_holds ? "" : " INVALID");
            if (!relation_holds) {
                ++stimulus_failures;
                ++failures;
            }

            cpld_data_t write = fresh_bus();
            write.MMU.ram_en_n = FALSE;
            write.MMU.bus_wr_n = FALSE;
            write.MMU.mem_address = 0x0D123;
            write.MMU.cpu_rw = FALSE;
            write.MMU.cpu_driver_valid = TRUE;
            write.MMU.cpu_driver_data = ram_byte;
            (void)memory_controller_access(&write, 0xD123, ram_byte);

            inject_pair(bus, entry.pair, cpu_byte, cpld_byte, external_byte);
            ++checks;
            if (!validation_aborts(bus)) {
                ++failures;
                std::printf("FAIL B03 %s %s-byte conflict was accepted\n",
                            entry.name, same_byte ? "same" : "different");
            }
        }
    }

    for (bool same_byte : {true, false}) {
        const uint8_t first_byte = same_byte ? 0x00 : 0x35;
        const uint8_t second_byte = same_byte ? 0x00 : 0xCA;
        const bool relation_holds = same_byte ? first_byte == second_byte
                                               : first_byte != second_byte;
        ++stimulus_checks;
        std::printf("R03 stimuli two external cards %s: %02X/%02X%s\n",
                    same_byte ? "same" : "different", first_byte, second_byte,
                    relation_holds ? "" : " INVALID");
        if (!relation_holds) {
            ++stimulus_failures;
            ++failures;
        }
        const pid_t child = fork();
        if (child == 0) {
            const struct rlimit no_core = {0, 0};
            (void)setrlimit(RLIMIT_CORE, &no_core);
            ExternalCardBusFixture bus{4, 5};
            bus.card(4).expansion_enabled = true;
            bus.card(5).expansion_enabled = true;
            bus.card(4).expansion_rom[0] = same_byte ? 0x00 : 0x35;
            bus.card(5).expansion_rom[0] = same_byte ? 0x00 : 0xCA;
            const auto device = bus.device();
            cpld_data_t pins = fresh_bus();
            pins.MMU.cpu_address = 0xC800;
            pins.MMU.IOSTB_N = FALSE;
            pins.MMU.DEVSEL_N = TRUE;
            pins.MMU.IOSEL_N = TRUE;
            pins.IOU.c0bx_n = TRUE;
            uint8_t byte = 0;
            (void)board_service_external_access(&pins, &device, &byte);
            _exit(0);
        }
        int status = 0;
        ++checks;
        if (child <= 0 || waitpid(child, &status, 0) != child ||
            !WIFSIGNALED(status) || WTERMSIG(status) != SIGABRT) {
            ++failures;
            std::printf("FAIL B03 two external cards with %s bytes did not abort\n",
                        same_byte ? "same" : "different");
        }
    }

    // This is the old unconditional DATA assignment on a memory read: the
    // actual CPLD OE is asserted while DATA_EN_N says the IOU is not selected.
    // The board check must report the raw CPLD driver and the SRAM driver.
    cpld_data_t old_unconditional_oe = fresh_bus();
    old_unconditional_oe.MMU.ram_en_n = FALSE;
    old_unconditional_oe.MMU.bus_rd_n = FALSE;
    old_unconditional_oe.MMU.cpld_driver_valid = TRUE;
    old_unconditional_oe.MMU.cpld_driver_enable = 0xFF;
    old_unconditional_oe.MMU.cpld_driver_data = 0;
    ++checks;
    if (!validation_aborts(old_unconditional_oe)) {
        ++failures;
        std::puts("FAIL B07 board check accepted old unconditional DATA OE on an SRAM read");
    } else {
        std::puts("B07 old unconditional DATA OE mutation: board check aborted with DATA_EN_N inactive");
    }

    std::printf("B03 physical DATA conflict matrix: %u abort checks, %u failures\n",
                checks, failures);
    std::printf("R03 driver-pair stimulus relations: %u checks, %u failures\n",
                stimulus_checks, stimulus_failures);
    return failures;
}

static unsigned test_memory_conflict_guards(void)
{
    struct GuardCase {
        const char *name;
        bool_t ram;
        bool_t flash;
        bool_t iou;
        bool_t read_strobe;
        bool_t write_strobe;
        bool_t cpld_drive;
    };
    static const GuardCase cases[] = {
        {"simultaneous RAM+flash CE with idle strobes", TRUE, TRUE, FALSE, TRUE, TRUE, FALSE},
        {"orphan read strobe", FALSE, FALSE, FALSE, FALSE, TRUE, FALSE},
        {"orphan write strobe", FALSE, FALSE, FALSE, TRUE, FALSE, FALSE},
        {"simultaneous read/write strobes", TRUE, FALSE, FALSE, FALSE, FALSE, FALSE},
        {"flash write strobe", FALSE, TRUE, FALSE, TRUE, FALSE, FALSE},
        {"SRAM+IOU logical selection", TRUE, FALSE, TRUE, TRUE, TRUE, TRUE},
        {"flash+IOU logical selection", FALSE, TRUE, TRUE, TRUE, TRUE, TRUE}
    };
    unsigned checks = 0;
    unsigned failures = 0;
    for (const auto &entry : cases) {
        cpld_data_t bus = fresh_bus();
        bus.MMU.ram_en_n = !entry.ram;
        bus.MMU.rom_en_n = !entry.flash;
        bus.IOU.data_en_n = !entry.iou;
        bus.MMU.bus_rd_n = entry.read_strobe;
        bus.MMU.bus_wr_n = entry.write_strobe;
        bus.MMU.cpld_driver_valid = entry.cpld_drive;
        bus.MMU.cpld_driver_enable = entry.cpld_drive ? 0xFF : 0;
        bus.MMU.cpld_driver_data = 0;
        ++checks;
        if (!validation_aborts(bus)) {
            ++failures;
            std::printf("FAIL B02 guard accepted %s\n", entry.name);
        }
    }
    ++checks;
    if (!invalid_write_does_not_mutate_sram()) {
        ++failures;
        std::puts("FAIL B02 invalid simultaneous-CE write mutated SRAM or was not rejected");
    } else {
        std::puts("B02 invalid simultaneous-CE write aborted before SRAM mutation");
    }
    for (bool write_strobe : {true, false}) {
        ++checks;
        if (!denied_memory_strobe_aborts_before_access(write_strobe)) {
            ++failures;
            std::printf("FAIL R02 denied memory %s strobe was not rejected before access\n",
                        write_strobe ? "write" : "read");
        } else {
            std::printf("R02 denied memory %s strobe aborted before access; SRAM sentinel unchanged\n",
                        write_strobe ? "write" : "read");
        }
    }
    std::printf("B02/R02 memory select/strobe guards: %u checks, %u failures\n",
                checks, failures);
    return failures;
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
    failures += test_memory_conflict_guards();
    failures += test_driver_conflict_matrix();
    rom_backing_set_trace(nullptr);
    return failures;
}
