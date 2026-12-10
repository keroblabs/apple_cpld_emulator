#include <cstdio>
#include <cstring>

#include "board_service.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "rtl_cpu_65816.h"
#include "rtl_model.h"

namespace {

bool run_read_completion_probe(uint16_t address, const char *name)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};

    memory_controller_init();
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    mmu_controller_init();
    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.regs.pc = address;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.e = TRUE;

    std::fprintf(stderr,
                 "Production CPU completion probe target=%s address=$%04X "
                 "enters board_service_cpu_cycle\n",
                 name, static_cast<unsigned>(address));
    board_service_cpu_cycle(&cpu, &cpld, nullptr);

    const bool completed = cpld.MMU.cpu_bus_valid &&
                           cpld.MMU.cpu_rw &&
                           cpld.MMU.cpu_address == address &&
                           cpu.instr_index == 1 &&
                           cpu.instr_trace[0].instr_mode == Instr_State_BusRead &&
                           cpu.instr_trace[0].instr_addr == address &&
                           cpu.instr_trace[0].instr_bytes == cpu.data_xfer &&
                           cpu.instr_state == Instr_State_Done && !cpu.bus_busy;
    if (!completed) {
        std::fprintf(stderr,
                     "FAIL production completion target=%s bus_valid=%u "
                     "cpu_address=$%04X trace_count=%u trace_addr=$%04X "
                     "trace_byte=$%02X data_xfer=$%02X instr_state=%u busy=%u\n",
                     name, cpld.MMU.cpu_bus_valid,
                     static_cast<unsigned>(cpld.MMU.cpu_address), cpu.instr_index,
                     static_cast<unsigned>(cpu.instr_trace[0].instr_addr),
                     cpu.instr_trace[0].instr_bytes, cpu.data_xfer,
                     static_cast<unsigned>(cpu.instr_state), cpu.bus_busy);
        return false;
    }

    std::printf("PASS production CPU completion target=%s address=$%04X "
                "sampled=$%02X traced=$%02X via board_service_cpu_cycle/rtl_cpu_complete\n",
                name, static_cast<unsigned>(address), cpu.data_xfer,
                cpu.instr_trace[0].instr_bytes);
    return true;
}

} // namespace

int run_em0001_production_completion_probe(const char *target)
{
    if (target == nullptr) return 2;
    rtl_model_init();

    if (std::strcmp(target, "sram") == 0)
        return run_read_completion_probe(0x0200, "SRAM") ? 0 : 1;
    if (std::strcmp(target, "cpld") == 0)
        return run_read_completion_probe(0xFFC0, "CPLD boot ROM") ? 0 : 1;
    if (std::strcmp(target, "both") == 0) {
        const bool sram_ok = run_read_completion_probe(0x0200, "SRAM");
        const bool cpld_ok = run_read_completion_probe(0xFFC0, "CPLD boot ROM");
        return sram_ok && cpld_ok ? 0 : 1;
    }

    std::fprintf(stderr, "Unknown EM-0001 production probe target: %s\n", target);
    return 2;
}
