#include "board_service.h"

#include "iomem_controller.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rtl_model.h"
#include "spi_controller.h"

#include <stdio.h>
#include <stdlib.h>

static void invalid_board_bus(const cpld_data_t *cpld, const char *reason,
                              unsigned external_owner)
{
    const cpld_model_MMU_t *mmu = &cpld->MMU;
    fprintf(stderr,
            "Invalid physical DATA bus (%s) mode=%s CPU=$%04X physical=$%05X "
            "phase=%u RESET=%u DMA_N=%u CPU_RW=%u RAM_EN_N=%u ROM_EN_N=%u "
            "BUS_RD_N=%u BUS_WR_N=%u DATA_EN_N=%u CPLD_OE=%02X drivers="
            "CPU:%u SRAM:%u FLASH:%u CPLD:%u EXT:%u(owner=%u) "
            "values CPU=%02X SRAM=%02X FLASH=%02X CPLD=%02X EXT=%02X\n",
            reason, cpld->mode == CPLD_MODE_INTEGRATED ? "integrated" : "desktop",
            (unsigned)mmu->cpu_address, (unsigned)mmu->mem_address,
            mmu->phi_0, mmu->reset_n, mmu->dma_n, mmu->cpu_rw,
            mmu->ram_en_n, mmu->rom_en_n, mmu->bus_rd_n, mmu->bus_wr_n,
            cpld->IOU.data_en_n, mmu->cpld_driver_enable,
            mmu->cpu_driver_valid, mmu->ram_driver_valid,
            mmu->rom_driver_valid, mmu->cpld_driver_valid,
            mmu->external_driver_valid, external_owner,
            mmu->cpu_driver_data, mmu->ram_driver_data, mmu->rom_driver_data,
            mmu->cpld_driver_data, mmu->external_driver_data);
    abort();
}

void board_service_validate_data_bus(cpld_data_t *cpld)
{
    cpld_model_MMU_t *mmu = &cpld->MMU;
    memory_controller_validate(cpld, mmu->cpu_address);

    if (!mmu->cpu_bus_valid && (!mmu->bus_rd_n || !mmu->bus_wr_n))
    {
        invalid_board_bus(cpld, "memory strobe asserted outside granted CPU transfer", 0);
    }
    if (mmu->cpu_bus_valid && !mmu->cpu_rw &&
        ( !mmu->cpu_driver_valid || mmu->bus_rd_n == FALSE ))
    {
        invalid_board_bus(cpld, "CPU write lacks sole bus ownership", 0);
    }
    if (mmu->cpu_bus_valid && mmu->cpu_rw && !mmu->bus_wr_n)
    {
        invalid_board_bus(cpld, "memory write strobe asserted during CPU read", 0);
    }
}

uint8_t board_service_resolve_data_bus(cpld_data_t *cpld)
{
    cpld_model_MMU_t *mmu = &cpld->MMU;
    board_service_validate_data_bus(cpld);

    const unsigned drivers = mmu->cpu_driver_valid + mmu->ram_driver_valid +
                             mmu->rom_driver_valid + mmu->cpld_driver_valid +
                             mmu->external_driver_valid;
    if (drivers > 1)
    {
        invalid_board_bus(cpld, "multiple physical DATA drivers", mmu->external_driver_owner);
    }

    if (mmu->cpu_driver_valid) return mmu->cpu_driver_data;
    if (mmu->ram_driver_valid) return mmu->ram_driver_data;
    if (mmu->rom_driver_valid) return mmu->rom_driver_data;
    if (mmu->cpld_driver_valid) return mmu->cpld_driver_data;
    if (mmu->external_driver_valid) return mmu->external_driver_data;

    // Deterministic open-bus compatibility policy for undriven host reads.
    return 0;
}

bool_t board_service_external_access(cpld_data_t *cpld,
                                    const slot_bus_device_t *external, uint8_t *data_out)
{
    cpld->MMU.external_driver_valid = FALSE;
    cpld->MMU.external_driver_data = 0;
    cpld->MMU.external_driver_owner = 0;
    board_service_validate_data_bus(cpld);
    const slot_bus_cycle_t cycle = {
        .address = cpld->MMU.cpu_address,
        .data = cpld->MMU.data_in,
        .is_read = cpld->MMU.cpu_rw,
        .reset_n = cpld->MMU.reset_n,
        .valid = cpld->MMU.cpu_bus_valid,
        .devsel_n = cpld->MMU.DEVSEL_N,
        .iosel_n = cpld->MMU.IOSEL_N,
        .iostb_n = cpld->MMU.IOSTB_N,
        .c0bx_n = cpld->IOU.c0bx_n
    };
    const bool_t selected = !cycle.devsel_n || !cycle.iosel_n ||
                            !cycle.iostb_n || !cycle.c0bx_n;
    if (selected && (!cycle.valid || !cpld->MMU.ram_en_n || !cpld->MMU.rom_en_n ||
                     !cpld->MMU.bus_rd_n || !cpld->MMU.bus_wr_n || !cpld->IOU.data_en_n)) {
        fprintf(stderr, "Invalid or overlapping logical slot selection at $%04X\n", cycle.address);
        abort();
    }

    const bool_t drives = external->access(external->context, &cycle, data_out);
    if (drives && (!selected || !cycle.is_read)) {
        invalid_board_bus(cpld, "external device drove outside a selected read",
                          external->driver_id ? external->driver_id(external->context) : 0);
    }
    if (drives) {
        cpld->MMU.external_driver_valid = TRUE;
        cpld->MMU.external_driver_data = *data_out;
        cpld->MMU.external_driver_owner = external->driver_id
                                         ? external->driver_id(external->context) : 0;
        board_service_validate_data_bus(cpld);
    }
    return drives;
}

void board_service_cpu_cycle(rtl_access_t *cpu, cpld_data_t *cpld,
                             const slot_bus_device_t *external)
{
    bool_t is_read;
    bool_t is_cpu_bus_transaction;
    bool_t rtl_bus_valid;

    if (cpu == NULL || cpld == NULL) return;

    rtl_cpu_execute(cpu);
    if (cpu->cpu_halt == CPU_HALT_NONE) {
        spi_controller_process(cpld);
        if (cpld->mode == CPLD_MODE_INTEGRATED) iomem_controller_process();

        is_read = (cpu->instr_state == Instr_State_BusWrite) ? FALSE : TRUE;
        is_cpu_bus_transaction = (cpu->instr_state == Instr_State_BusRead) ||
                                 (cpu->instr_state == Instr_State_BusWrite);
        rtl_bus_valid = rtl_model_iterate(cpu->addr_req, is_read, cpu->data_xfer,
                                          &cpld->MMU, &cpld->IOU);
        board_service_validate_data_bus(cpld);
        if (is_cpu_bus_transaction && rtl_bus_valid) {
            // The observer sees only the completed CPU transaction and its
            // original bus signals. It never consumes decoded MMU outputs.
            mmu_controller_access((uint16_t)cpu->addr_req, cpu->data_xfer,
                                  is_read);
        }
        if (is_cpu_bus_transaction && external) {
            uint8_t external_data = 0;
            (void)board_service_external_access(cpld, external, &external_data);
        }
        (void)memory_controller_access(cpld, cpu->addr_req, cpu->data_xfer);
        cpu->data_xfer = board_service_resolve_data_bus(cpld);
    }

    rtl_cpu_complete(cpu);
    if (external && external->tick) external->tick(cpu->cpu_cycles);
}
