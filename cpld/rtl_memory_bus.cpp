#include "rtl_interface.h"

// Each state is processed by one call to the central Verilator scheduler.
// Clock phases are deliberately explicit rather than hiding eval() in here.
enum
{
    BUS_STATE_IDLE = 0,
    BUS_STATE_WAIT_RISE,
    BUS_STATE_WAIT_FALL
};

enum
{
    BUS_XFER_PHASE_IDLE = 0,
    BUS_XFER_PHASE_REQ,
    BUS_XFER_PHASE_PROCESS,
    BUS_XFER_PHASE_DONE
};

// The host observes generated clocks only. Sample once after PH3 has risen
// inside the active PHI2_O high phase, then wait for the PHI2_O falling edge
// which terminates writes before acknowledging the synchronous CPU core.
void memory_bus_latch( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    rtl_model_t *rtl = context->p_model;

    if( mmu->bus_state == BUS_STATE_WAIT_RISE && rtl->PHI2_O &&
        rtl_model_observe_ph3( rtl ) )
    {
        cpu_bus_capture( context );
        rtl_interconnect_capture( context );
        mmu->bus_state = BUS_STATE_WAIT_FALL;
        mmu->bus_xfer_phase = BUS_XFER_PHASE_PROCESS;
    }
    else if( mmu->bus_state == BUS_STATE_WAIT_FALL && !rtl->PHI2_O )
    {
        mmu->bus_state = BUS_STATE_IDLE;
        mmu->bus_xfer_phase = BUS_XFER_PHASE_DONE;
    }
}

void memory_bus_reset( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    mmu->bus_state = BUS_STATE_IDLE;
    mmu->bus_xfer_phase = BUS_XFER_PHASE_IDLE;
    mmu->cpu_address = 0;
    mmu->cpu_rw = FALSE;
    mmu->data_in = 0;
    mmu->data_out = 0;
    mmu->mem_address = 0;
    mmu->IOSEL_N = TRUE;
    mmu->IOSTB_N = TRUE;
    mmu->DEVSEL_N = TRUE;
    context->iou->c0bx_n = TRUE;
    context->iou->data_en_n = TRUE;
    mmu->ram_en_n = TRUE;
    mmu->bus_rd_n = TRUE;
    mmu->bus_wr_n = TRUE;
}

void memory_bus_request( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    mmu->bus_state = BUS_STATE_WAIT_RISE;
    mmu->bus_xfer_phase = BUS_XFER_PHASE_REQ;
}

void memory_bus_cancel( cpld_model_t *context )
{
    context->mmu->bus_state = BUS_STATE_IDLE;
    context->mmu->bus_xfer_phase = BUS_XFER_PHASE_IDLE;
    context->mmu->cpu_bus_valid = FALSE;
}

bool_t memory_bus_is_done( cpld_model_t *context )
{
    return context->mmu->bus_xfer_phase == BUS_XFER_PHASE_DONE;
}

void memory_bus_ack( cpld_model_t *context )
{
    if( memory_bus_is_done( context ) )
    {
        context->mmu->bus_xfer_phase = BUS_XFER_PHASE_IDLE;
    }
}
