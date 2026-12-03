#ifndef external_card_fixture_h
#define external_card_fixture_h

#include <array>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

#include "slot_bus.h"

struct FixtureRegisters {
    std::array<uint8_t, 16> bytes{};
    unsigned reads = 0;
    unsigned writes = 0;

    bool_t access(const slot_bus_cycle_t &cycle, uint8_t *data_out)
    {
        auto &reg = bytes[cycle.address & 0x0F];
        if (cycle.is_read) {
            ++reads;
            *data_out = reg;
            return TRUE;
        }
        ++writes;
        reg = cycle.data;
        return FALSE;
    }
};

struct ExternalCardFixture {
    unsigned slot;
    std::array<uint8_t, 0x100> slot_rom{};
    std::array<uint8_t, 0x800> expansion_rom{};
    FixtureRegisters io;
    bool expansion_enabled = false;
    unsigned slot_entries = 0;
    unsigned expansion_reads = 0;

    bool_t access(const slot_bus_cycle_t &cycle, uint8_t *data_out)
    {
        if (!cycle.reset_n) expansion_enabled = false;
        if (!cycle.valid) return FALSE;

        if (!cycle.devsel_n && ((cycle.address >> 4) & 7u) == slot)
            return io.access(cycle, data_out);

        if (!cycle.iosel_n && ((cycle.address >> 8) & 7u) == slot) {
            expansion_enabled = true;
            ++slot_entries;
            if (cycle.is_read) *data_out = slot_rom[cycle.address & 0xFF];
            return cycle.is_read;
        }

        const bool drive = !cycle.iostb_n && expansion_enabled && cycle.is_read;
        if (drive) {
            *data_out = expansion_rom[cycle.address & 0x7FF];
            ++expansion_reads;
        }
        // The card sees CFFF on its address lines even under a ROM override.
        if (cycle.address == 0xCFFF) expansion_enabled = false;
        return drive;
    }
};

class ExternalCardBusFixture {
public:
    explicit ExternalCardBusFixture(std::initializer_list<unsigned> installed)
    {
        for (unsigned slot : installed) {
            if (slot < 1 || slot > 7 || slot == 3) std::abort();
            cards.emplace_back();
            auto &card = cards.back();
            card.slot = slot;
            card.slot_rom[0] = 0x80 | slot;
            card.slot_rom[0xFF] = 0xFF;
            card.expansion_rom[0] = 0xF0 | slot;
            card.expansion_rom[0x7FF] = 0xA0 | slot;
        }
    }

    ExternalCardFixture &card(unsigned slot)
    {
        for (auto &card : cards) {
            if (card.slot == slot) return card;
        }
        std::abort();
    }

    slot_bus_device_t device()
    {
        return {this, observe, nullptr, identify_driver};
    }

    FixtureRegisters a2vga;
    unsigned last_driver = 0;

private:
    std::vector<ExternalCardFixture> cards;

    static bool_t observe(void *context, const slot_bus_cycle_t *cycle, uint8_t *data_out)
    {
        auto &bus = *static_cast<ExternalCardBusFixture *>(context);
        bus.last_driver = 0;
        if (cycle->valid && !cycle->c0bx_n && bus.a2vga.access(*cycle, data_out))
            bus.last_driver = 3;
        for (auto &card : bus.cards) {
            uint8_t byte;
            if (!card.access(*cycle, &byte)) continue;
            if (bus.last_driver) {
                std::fprintf(stderr, "External cards %u and %u both drove $%04X\n",
                             bus.last_driver, card.slot, cycle->address);
                std::abort();
            }
            bus.last_driver = card.slot;
            *data_out = byte;
        }
        return bus.last_driver != 0;
    }

    static unsigned identify_driver(void *context)
    {
        return static_cast<ExternalCardBusFixture *>(context)->last_driver;
    }
};

#endif
