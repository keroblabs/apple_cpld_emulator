#include "rtl_interface.h"

// The 65816 produces a complete bus request before it can be completed.
// Keep the CPU address distinct from the physical address decoded by the MMU.
void cpu_bus_request( cpld_model_t *context, uint32_t address, bool_t cpu_rw, uint8_t data_in )
{
    cpld_model_MMU_t *mmu = context->mmu;

    mmu->cpu_address = address & 0x0FFFF;
    mmu->cpu_rw = cpu_rw;
    mmu->data_in = data_in;
    mmu->data_out = 0;
    memory_bus_request( context );
}

void cpu_bus_process( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    rtl_model_t *rtl = context->p_model;

    rtl->ADDR = mmu->cpu_address;
    rtl->CPU_RW = mmu->cpu_rw;

    // DATA is the external CPU's input into the split Verilator inout.  The
    // generated DATA__en is an RTL output-enable mask and must only be read.
    if( !mmu->cpu_rw )
    {
        rtl->DATA = mmu->data_in;
    }
}

// Called only after evaluating the final high PHI_0 phase.
void cpu_bus_capture( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    rtl_model_t *rtl = context->p_model;

    mmu->data_out = 0;
    context->iou->data_bus = 0;
    mmu->ram_driver_valid = FALSE;
    mmu->rom_driver_valid = FALSE;
    mmu->external_driver_valid = FALSE;
    mmu->external_driver_data = 0;
    mmu->external_driver_owner = 0;

    mmu->cpu_driver_valid = !mmu->cpu_rw && rtl->RESET && rtl->PHIO_0;
    mmu->cpu_driver_data = rtl->DATA;
    mmu->cpld_driver_enable = static_cast<uint8_t>( rtl->DATA__en );
    mmu->cpld_driver_valid = mmu->cpld_driver_enable != 0;
    mmu->cpld_driver_data = static_cast<uint8_t>( rtl->DATA__out );

    if( mmu->cpld_driver_valid )
    {
        mmu->data_out = mmu->cpld_driver_data;
        context->iou->data_bus = mmu->data_out;
    }
}
