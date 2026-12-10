#include "rtl_interface.h"
#include "memory_controller.h"

#include <cstdio>
#include <cstdlib>

enum
{
    BUS_STATE_IDLE = 0,
    BUS_STATE_WAIT_RISE,
    BUS_STATE_WAIT_FALL,
    BUS_STATE_WAIT_SAMPLE
};

enum
{
    BUS_XFER_PHASE_IDLE = 0,
    BUS_XFER_PHASE_REQ,
    BUS_XFER_PHASE_PROCESS,
    BUS_XFER_PHASE_DONE
};

static void invalid_write(const cpld_model_MMU_t *mmu, uint32_t physical_address,
                          const char *reason)
{
    uint8_t sram_before = 0;
    const bool_t sram_address_valid =
        memory_controller_inspect_physical(physical_address, &sram_before);
    std::fprintf(stderr,
                 "Invalid CPU SRAM write (%s) CPU=$%04X physical=$%05X "
                 "PHI2_O=%u PH3=%u RESET=%u DMA_N=%u CPU_RW=%u "
                 "CE_N=%u RD_N=%u WE_N=%u CPU_DATA_VALID=%u DATA=%02X\n",
                 reason, static_cast<unsigned>(mmu->cpu_address),
                 static_cast<unsigned>(physical_address), mmu->phi2_o,
                 mmu->phi_3, mmu->reset_n, mmu->dma_n, mmu->cpu_rw,
                 mmu->ram_en_n, mmu->bus_rd_n, mmu->bus_wr_n,
                 mmu->cpu_driver_valid, mmu->cpu_driver_data);
    std::fprintf(stderr, "SRAM_BEFORE_MUTATION valid=%u value=$%02X\n",
                 sram_address_valid, sram_before);
    std::abort();
}

static const char *write_phase_invalid_reason(
    const cpld_model_MMU_t *mmu,
    bool_t previous_phi2_o, bool_t previous_ram_en_n,
    bool_t previous_bus_rd_n, bool_t previous_bus_wr_n,
    uint32_t previous_mem_address,
    uint8_t previous_cpld_driver_enable,
    bool_t write_phase_contention, bool_t write_phase_pin_invalid,
    uint32_t write_phase_mem_address)
{
    const bool_t sram_driver = !previous_ram_en_n && !previous_bus_rd_n;
    const bool_t cpld_driver = previous_cpld_driver_enable != 0;
    const unsigned physical_drivers = mmu->cpu_driver_valid + sram_driver +
                                      cpld_driver + mmu->external_driver_valid;

    if (!previous_phi2_o || mmu->phi2_o || !mmu->reset_n || !mmu->dma_n)
        return "write termination outside a granted PHI2 edge";
    if (mmu->cpu_rw)
        return "write termination while CPU R/W is read";
    if (previous_ram_en_n || !previous_bus_rd_n || previous_bus_wr_n)
        return "SRAM CE/WE/read strobes were invalid before termination";
    if (write_phase_contention || cpld_driver || mmu->external_driver_valid)
        return "physical DATA contention during SRAM write";
    if (write_phase_pin_invalid ||
        write_phase_mem_address != previous_mem_address)
        return "physical SRAM write pins changed during the active phase";
    if (!mmu->ram_en_n && !mmu->bus_rd_n && !mmu->bus_wr_n)
        return "SRAM read and write strobes overlapped at termination";
    if (!mmu->cpu_driver_valid || !mmu->cpu_write_data_valid ||
        mmu->cpu_driver_data != mmu->data_in)
        return "write terminated without valid CPU DATA ownership";
    if (physical_drivers != 1)
        return "SRAM write did not have exactly one physical DATA driver";
    return nullptr;
}

// Capture the physical expansion write bus while its PHI2-qualified selects
// and CPU data are still valid. External-device effects are dispatched by
// board_service after the later common CPU completion boundary.
static void capture_write_cycle(cpld_model_MMU_t *mmu,
                                bool_t devsel_n, bool_t iosel_n,
                                bool_t iostb_n, bool_t c0bx_n,
                                bool_t data_en_n, bool_t ram_en_n,
                                bool_t bus_rd_n, bool_t bus_wr_n,
                                uint32_t mem_address)
{
    mmu->cpu_write_cycle_valid = TRUE;
    mmu->cpu_write_terminated = TRUE;
    mmu->cpu_write_data_valid = mmu->cpu_driver_valid;
    mmu->cpu_write_data = mmu->cpu_driver_data;
    mmu->cpu_write_address = mmu->cpu_address;
    mmu->cpu_write_mem_address = mem_address;
    mmu->cpu_write_devsel_n = devsel_n;
    mmu->cpu_write_iosel_n = iosel_n;
    mmu->cpu_write_iostb_n = iostb_n;
    mmu->cpu_write_c0bx_n = c0bx_n;
    mmu->cpu_write_ram_en_n = ram_en_n;
    mmu->cpu_write_bus_rd_n = bus_rd_n;
    mmu->cpu_write_bus_wr_n = bus_wr_n;
    mmu->cpu_write_data_en_n = data_en_n;
}

// Called after both edges of every CLK_14M period: first after the master
// falling edge, then after the master rising edge. The master-falling call is
// the required half-period sample following a generated PHI2_O falling edge.
void memory_bus_latch( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    rtl_model_t *rtl = context->p_model;

    // The software fields describe the most recently observed physical pins.
    // Retain that pre-edge state to detect real SRAM write termination and to
    // preserve external write selects before PHI_0 deasserts them.
    const bool_t previous_phi2_o = mmu->phi2_o;
    const bool_t previous_ram_en_n = mmu->ram_en_n;
    const bool_t previous_bus_rd_n = mmu->bus_rd_n;
    const bool_t previous_bus_wr_n = mmu->bus_wr_n;
    const bool_t previous_write_active = !previous_ram_en_n &&
                                         previous_bus_rd_n &&
                                         !previous_bus_wr_n;
    const uint32_t previous_mem_address = mmu->mem_address;
    const bool_t previous_devsel_n = mmu->DEVSEL_N;
    const bool_t previous_iosel_n = mmu->IOSEL_N;
    const bool_t previous_iostb_n = mmu->IOSTB_N;
    const bool_t previous_c0bx_n = context->iou->c0bx_n;
    const bool_t previous_data_en_n = context->iou->data_en_n;
    const uint8_t previous_cpld_driver_enable = mmu->cpld_driver_enable;

    rtl_interconnect_capture( context );

    const bool_t phi2_rose = !previous_phi2_o && mmu->phi2_o;
    const bool_t phi2_fell = previous_phi2_o && !mmu->phi2_o;
    const bool_t master_rising_edge = rtl->CLK_14M;
    const bool_t master_falling_edge = !rtl->CLK_14M;

    if( phi2_rose && mmu->bus_state == BUS_STATE_WAIT_RISE )
    {
        mmu->last_phi2_rise_edge = mmu->master_half_edge_counter;
        mmu->bus_state = BUS_STATE_WAIT_FALL;
        mmu->bus_xfer_phase = BUS_XFER_PHASE_PROCESS;
        if( !mmu->cpu_rw )
        {
            // The byte remains private on this edge. It becomes a physical
            // CPU DATA driver only on the next master rising edge (+T).
            mmu->cpu_write_publish_pending = TRUE;
        }
    }

    if( master_rising_edge && mmu->cpu_write_publish_pending &&
        mmu->phi2_o && !phi2_rose )
    {
        rtl->DATA = mmu->data_in;
        rtl->eval(); // settle the pin without manufacturing another clock edge
        mmu->cpu_driver_data = mmu->data_in;
        mmu->cpu_driver_valid = TRUE;
        mmu->cpu_write_data_valid = TRUE;
        mmu->cpu_write_publish_pending = FALSE;
        mmu->last_write_publish_edge = mmu->master_half_edge_counter;
    }

    const bool_t current_write_active = !mmu->ram_en_n && mmu->bus_rd_n &&
                                        !mmu->bus_wr_n;
    if( current_write_active )
    {
        if( !mmu->cpu_write_phase_started )
        {
            mmu->cpu_write_phase_started = TRUE;
            mmu->cpu_write_phase_mem_address = mmu->mem_address;
        }
        else if( mmu->cpu_write_phase_mem_address != mmu->mem_address )
        {
            mmu->cpu_write_phase_pin_invalid = TRUE;
        }

        if( rtl->CPU_RW || !mmu->reset_n || !mmu->dma_n )
            mmu->cpu_write_phase_pin_invalid = TRUE;
        if( mmu->cpld_driver_enable != 0 || mmu->external_driver_valid )
            mmu->cpu_write_phase_contention = TRUE;
        if( mmu->cpu_driver_valid &&
            (!mmu->cpu_write_data_valid ||
             rtl->DATA != mmu->cpu_driver_data ||
             mmu->cpu_driver_data != mmu->data_in) )
            mmu->cpu_write_phase_pin_invalid = TRUE;
    }
    const bool_t write_terminated = previous_write_active &&
                                    !current_write_active;
    if( write_terminated && mmu->bus_state == BUS_STATE_WAIT_FALL )
    {
        // RESET/DMA can cancel a transfer while its strobes are dropping.
        // Such a denied/aborted transaction is not published into SRAM.
        if( mmu->reset_n && mmu->dma_n )
        {
            const char *reason = write_phase_invalid_reason(
                mmu, previous_phi2_o, previous_ram_en_n,
                previous_bus_rd_n, previous_bus_wr_n,
                previous_mem_address,
                previous_cpld_driver_enable,
                mmu->cpu_write_phase_contention,
                mmu->cpu_write_phase_pin_invalid,
                mmu->cpu_write_phase_mem_address);
            if( reason != nullptr )
                invalid_write( mmu, previous_mem_address, reason );

            // This is the SRAM model's write edge. Validate all physical bus
            // owners before touching RAM, using the CE/WE/address pins and
            // CPU byte confirmed throughout the active write interval.
            if( !memory_controller_commit_write( previous_mem_address,
                                                 mmu->cpu_driver_data ) )
                invalid_write( mmu, previous_mem_address,
                               "physical SRAM address out of range" );
            mmu->cpu_write_sram_committed = TRUE;
            mmu->last_sram_write_commit_edge = mmu->master_half_edge_counter;
            ++mmu->sram_write_commit_count;
        }
    }

    if( phi2_fell )
    {
        mmu->last_phi2_fall_edge = mmu->master_half_edge_counter;

        if( !mmu->cpu_rw )
        {
            // These are the final pre-deassertion select/address values. The
            // current pin values are already in the next PHI2 low phase.
            capture_write_cycle( mmu, previous_devsel_n, previous_iosel_n,
                                 previous_iostb_n, previous_c0bx_n,
                                 previous_data_en_n, previous_ram_en_n,
                                 previous_bus_rd_n, previous_bus_wr_n,
                                 previous_mem_address );

            // The processor's write driver ends with its physical write
            // interval. Keep only the captured transaction byte for the
            // post-PHI2 peripheral callback.
            mmu->cpu_driver_valid = FALSE;
            rtl->DATA = static_cast<uint8_t>( mmu->data_in ^ 0xFFu );
            rtl->eval();
        }

        if( mmu->bus_state == BUS_STATE_WAIT_FALL )
        {
            if( master_rising_edge && mmu->reset_n && mmu->dma_n )
            {
                mmu->bus_state = BUS_STATE_WAIT_SAMPLE;
                mmu->bus_xfer_phase = BUS_XFER_PHASE_PROCESS;
            }
        }
    }

    if( mmu->bus_state == BUS_STATE_WAIT_SAMPLE && master_falling_edge &&
        mmu->master_half_edge_counter == mmu->last_phi2_fall_edge + 1 )
    {
        // PHI2_O is intentionally low here. The CPU cycle is still valid:
        // RESET/DMA grant and the earlier PHI2_O edges determine ownership.
        if( !mmu->reset_n || !mmu->dma_n )
            return;
        if( !mmu->bus_wr_n )
            invalid_write( mmu, mmu->mem_address,
                           "SRAM WE extended beyond PHI2_O fall" );

        cpu_bus_capture( context );
        mmu->cpu_bus_valid = TRUE;
        mmu->last_bus_sample_edge = mmu->master_half_edge_counter;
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
    mmu->cpu_bus_valid = FALSE;
    mmu->resolved_data_valid = FALSE;
    mmu->cpu_driver_valid = FALSE;
    mmu->cpu_write_publish_pending = FALSE;
    mmu->cpu_write_data_valid = FALSE;
    mmu->cpu_write_cycle_valid = FALSE;
    mmu->cpu_write_terminated = FALSE;
    mmu->cpu_write_sram_committed = FALSE;
    mmu->cpu_write_phase_started = FALSE;
    mmu->cpu_write_phase_contention = FALSE;
    mmu->cpu_write_phase_pin_invalid = FALSE;
    mmu->cpu_write_phase_mem_address = 0;
    mmu->last_phi2_rise_edge = 0;
    mmu->last_write_publish_edge = 0;
    mmu->last_phi2_fall_edge = 0;
    mmu->last_bus_sample_edge = 0;
    mmu->last_data_capture_edge = 0;
    mmu->last_sram_write_commit_edge = 0;
    mmu->cpu_write_sram_commit_count_before = 0;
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
    mmu->cpu_bus_valid = FALSE;
    mmu->resolved_data_valid = FALSE;
    mmu->cpu_write_sram_commit_count_before = mmu->sram_write_commit_count;
    mmu->cpu_write_phase_started = FALSE;
    mmu->cpu_write_phase_contention = FALSE;
    mmu->cpu_write_phase_pin_invalid = FALSE;
    mmu->cpu_write_phase_mem_address = 0;
}

void memory_bus_cancel( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    mmu->bus_state = BUS_STATE_IDLE;
    mmu->bus_xfer_phase = BUS_XFER_PHASE_IDLE;
    mmu->cpu_bus_valid = FALSE;
    mmu->cpu_driver_valid = FALSE;
    mmu->cpu_write_publish_pending = FALSE;
    mmu->cpu_write_data_valid = FALSE;
    mmu->cpu_write_cycle_valid = FALSE;
    mmu->cpu_write_terminated = FALSE;
    mmu->cpu_write_sram_committed = FALSE;
    mmu->cpu_write_phase_started = FALSE;
    mmu->cpu_write_phase_contention = FALSE;
    mmu->cpu_write_phase_pin_invalid = FALSE;
    mmu->cpu_write_phase_mem_address = 0;
    mmu->resolved_data_valid = FALSE;
    context->p_model->DATA = static_cast<uint8_t>( mmu->data_in ^ 0xFFu );
    context->p_model->eval();
}

bool_t memory_bus_is_done( cpld_model_t *context )
{
    return context->mmu->bus_xfer_phase == BUS_XFER_PHASE_DONE;
}

void memory_bus_ack( cpld_model_t *context )
{
    if( memory_bus_is_done( context ) )
        context->mmu->bus_xfer_phase = BUS_XFER_PHASE_IDLE;
}
