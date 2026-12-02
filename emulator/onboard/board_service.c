#include "board_service.h"

#include "iomem_controller.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rtl_model.h"
#include "spi_controller.h"

#include <stdio.h>
#include <stdlib.h>

bool_t board_service_external_access(const cpld_data_t *cpld,
                                    const slot_bus_device_t *external, uint8_t *data_out)
{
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
        fprintf(stderr, "Unselected external device drove data at $%04X\n", cycle.address);
        abort();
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
        if (is_cpu_bus_transaction && rtl_bus_valid) {
            // The observer sees only the completed CPU transaction and its
            // original bus signals. It never consumes decoded MMU outputs.
            mmu_controller_access((uint16_t)cpu->addr_req, cpu->data_xfer,
                                  is_read);
        }
        uint8_t external_data;
        if (is_cpu_bus_transaction && external &&
            board_service_external_access(cpld, external, &external_data)) {
            cpu->data_xfer = external_data;
        } else {
            cpu->data_xfer = memory_controller_access(cpld, cpu->addr_req,
                                                      is_read, cpu->data_xfer);
        }
    }

    rtl_cpu_complete(cpu);
    if (external && external->tick) external->tick(cpu->cpu_cycles);
}
