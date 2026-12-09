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
            "phase=%u RESET=%u DMA_N=%u CPU_RW=%u RAM_EN_N=%u "
            "BUS_RD_N=%u BUS_WR_N=%u DATA_EN_N=%u CPLD_OE=%02X drivers="
            "CPU:%u SRAM:%u CPLD:%u EXT:%u(owner=%u) "
            "values CPU=%02X SRAM=%02X CPLD=%02X EXT=%02X\n",
            reason, cpld->mode == CPLD_MODE_INTEGRATED ? "integrated" : "desktop",
            (unsigned)mmu->cpu_address, (unsigned)mmu->mem_address,
            mmu->phi_0, mmu->reset_n, mmu->dma_n, mmu->cpu_rw,
            mmu->ram_en_n, mmu->bus_rd_n, mmu->bus_wr_n,
            cpld->IOU.data_en_n, mmu->cpld_driver_enable,
            mmu->cpu_driver_valid, mmu->ram_driver_valid,
            mmu->cpld_driver_valid,
            mmu->external_driver_valid, external_owner,
            mmu->cpu_driver_data, mmu->ram_driver_data,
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
        ( !mmu->cpu_write_data_valid || !mmu->cpu_write_terminated ||
          !mmu->bus_rd_n || !mmu->bus_wr_n ))
    {
        invalid_board_bus(cpld, "CPU write data or PHI2 termination invalid", 0);
    }
    if (mmu->cpu_bus_valid && !mmu->cpu_rw) {
        const bool_t physical_sram_write = !mmu->cpu_write_ram_en_n &&
                                            mmu->cpu_write_bus_rd_n &&
                                            !mmu->cpu_write_bus_wr_n;
        const uint64_t expected_commit_count =
            mmu->cpu_write_sram_commit_count_before + physical_sram_write;
        if (physical_sram_write != mmu->cpu_write_sram_committed ||
            mmu->sram_write_commit_count != expected_commit_count ||
            (physical_sram_write &&
             mmu->last_sram_write_commit_edge >= mmu->last_bus_sample_edge))
            invalid_board_bus(cpld, "SRAM write did not commit once before CPU completion", 0);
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
                             mmu->cpld_driver_valid + mmu->external_driver_valid;
    if (drivers > 1)
    {
        invalid_board_bus(cpld, "multiple physical DATA drivers", mmu->external_driver_owner);
    }

    mmu->resolved_data_valid = drivers != 0;
    if (mmu->cpu_driver_valid) return mmu->cpu_driver_data;
    if (mmu->ram_driver_valid) return mmu->ram_driver_data;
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
    const bool_t write_snapshot = !cpld->MMU.cpu_rw &&
                                  cpld->MMU.cpu_write_cycle_valid;
    const bool_t ram_en_n = write_snapshot ? cpld->MMU.cpu_write_ram_en_n
                                           : cpld->MMU.ram_en_n;
    const bool_t bus_rd_n = write_snapshot ? cpld->MMU.cpu_write_bus_rd_n
                                           : cpld->MMU.bus_rd_n;
    const bool_t bus_wr_n = write_snapshot ? cpld->MMU.cpu_write_bus_wr_n
                                           : cpld->MMU.bus_wr_n;
    const bool_t data_en_n = write_snapshot ? cpld->MMU.cpu_write_data_en_n
                                            : cpld->IOU.data_en_n;
    const slot_bus_cycle_t cycle = {
        .address = write_snapshot ? cpld->MMU.cpu_write_address
                                  : cpld->MMU.cpu_address,
        .data = write_snapshot ? cpld->MMU.cpu_write_data
                               : cpld->MMU.data_in,
        .is_read = cpld->MMU.cpu_rw,
        .reset_n = cpld->MMU.reset_n,
        .valid = cpld->MMU.cpu_bus_valid,
        .devsel_n = write_snapshot ? cpld->MMU.cpu_write_devsel_n
                                   : cpld->MMU.DEVSEL_N,
        .iosel_n = write_snapshot ? cpld->MMU.cpu_write_iosel_n
                                  : cpld->MMU.IOSEL_N,
        .iostb_n = write_snapshot ? cpld->MMU.cpu_write_iostb_n
                                  : cpld->MMU.IOSTB_N,
        .c0bx_n = write_snapshot ? cpld->MMU.cpu_write_c0bx_n
                                 : cpld->IOU.c0bx_n
    };
    const bool_t selected = !cycle.devsel_n || !cycle.iosel_n ||
                            !cycle.iostb_n || !cycle.c0bx_n;
    if (selected && (!cycle.valid || !ram_en_n || !bus_rd_n ||
                     !bus_wr_n || !data_en_n)) {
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
    uint8_t cpu_cycle_data;

    if (cpu == NULL || cpld == NULL) return;

    rtl_cpu_execute(cpu);
    if (cpu->cpu_halt == CPU_HALT_NONE) {
        spi_controller_process(cpld);
        // RTL gates the desktop mailbox after bootstrap. Keep the controller
        // service active in both modes without inspecting boot state or PC.
        iomem_controller_process();

        is_read = (cpu->instr_state == Instr_State_BusWrite) ? FALSE : TRUE;
        is_cpu_bus_transaction = (cpu->instr_state == Instr_State_BusRead) ||
                                 (cpu->instr_state == Instr_State_BusWrite);
        rtl_bus_valid = rtl_model_iterate(cpu->addr_req, is_read, cpu->data_xfer,
                                          &cpld->MMU, &cpld->IOU);
        if (rtl_bus_valid) {
            cpu_cycle_data = cpu->data_xfer;
            board_service_validate_data_bus(cpld);
            if (is_cpu_bus_transaction && external) {
                uint8_t external_data = 0;
                (void)board_service_external_access(cpld, external, &external_data);
            }
            (void)memory_controller_access(cpld, cpu->addr_req, cpu_cycle_data);
            if (is_read)
                cpu->data_xfer = board_service_resolve_data_bus(cpld);
            else
                cpu->data_xfer = cpu_cycle_data;
            if (is_cpu_bus_transaction) {
                // The video observer sees the completed bus byte and original
                // CPU address exactly once, after physical drivers resolve.
                mmu_controller_access((uint16_t)cpu->addr_req, cpu->data_xfer,
                                      is_read);
            }
            rtl_cpu_complete(cpu);
        }
    }
    else
        rtl_cpu_complete(cpu);

    if (external && external->tick) external->tick(cpu->cpu_cycles);
}
