#include "rtl_interface.h"

// The 65816 produces a complete bus request before it can be completed.
// Keep the requested write byte private until the oscillator scheduler
// publishes it one full CLK_14M period after PHI2_O rises.
void cpu_bus_request( cpld_model_t *context, uint32_t address, bool_t cpu_rw, uint8_t data_in )
{
    cpld_model_MMU_t *mmu = context->mmu;

    mmu->cpu_address = address & 0x0FFFF;
    mmu->cpu_rw = cpu_rw;
    mmu->data_in = data_in;
    mmu->data_out = 0;
    mmu->resolved_data_valid = FALSE;
    mmu->cpu_driver_valid = FALSE;
    mmu->cpu_write_publish_pending = FALSE;
    mmu->cpu_write_data_valid = FALSE;
    mmu->cpu_write_cycle_valid = FALSE;
    mmu->cpu_write_terminated = FALSE;
    mmu->cpu_write_sram_committed = FALSE;
    mmu->cpu_write_data = 0;
    mmu->ram_driver_valid = FALSE;
    mmu->external_driver_valid = FALSE;
    mmu->external_driver_data = 0;
    mmu->external_driver_owner = 0;
    mmu->last_phi2_rise_edge = 0;
    mmu->last_write_publish_edge = 0;
    mmu->last_phi2_fall_edge = 0;
    mmu->last_bus_sample_edge = 0;
    mmu->last_data_capture_edge = 0;
    mmu->last_sram_write_commit_edge = 0;
    context->p_model->ADDR = mmu->cpu_address;
    context->p_model->CPU_RW = mmu->cpu_rw;
    // A poison value is present numerically, but it is explicitly not a CPU
    // write driver until the scheduler reaches the +T publication boundary.
    context->p_model->DATA = static_cast<uint8_t>( data_in ^ 0xFFu );
    memory_bus_request( context );
}

// Called only at the post-PHI2 master-falling completion sample.
void cpu_bus_capture( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    rtl_model_t *rtl = context->p_model;

    mmu->data_out = 0;
    context->iou->data_bus = 0;
    mmu->ram_driver_valid = FALSE;
    mmu->external_driver_valid = FALSE;
    mmu->external_driver_data = 0;
    mmu->external_driver_owner = 0;

    mmu->cpu_driver_valid = FALSE;
    mmu->cpu_driver_data = rtl->DATA;
    mmu->cpld_driver_enable = static_cast<uint8_t>( rtl->DATA__en );
    mmu->cpld_driver_valid = mmu->cpld_driver_enable != 0;
    mmu->cpld_driver_data = static_cast<uint8_t>( rtl->DATA__out );
    mmu->last_data_capture_edge = mmu->master_half_edge_counter;

    if( mmu->cpld_driver_valid )
    {
        mmu->data_out = mmu->cpld_driver_data;
        context->iou->data_bus = mmu->data_out;
    }
}
