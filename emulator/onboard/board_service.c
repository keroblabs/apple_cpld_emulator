#include "board_service.h"

#include "iomem_controller.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rtl_model.h"
#include "spi_controller.h"

void board_service_cpu_cycle(rtl_access_t *cpu, cpld_data_t *cpld)
{
    bool_t is_read;
    bool_t is_cpu_bus_transaction;
    bool_t rtl_bus_valid;

    if (cpu == NULL || cpld == NULL) return;

    rtl_cpu_execute(cpu);
    if (cpu->cpu_halt == CPU_HALT_NONE) {
        spi_controller_process(cpld);
        iomem_controller_process();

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
        cpu->data_xfer = memory_controller_access(cpld, cpu->addr_req,
                                                  is_read, cpu->data_xfer);
    }

    rtl_cpu_complete(cpu);
    memory_controller_tick(cpld, cpu->cpu_cycles);
}
