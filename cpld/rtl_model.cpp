#include "rtl_model.h"
#include "rtl_interface.h"
#include <cstdio>
#include <cstdlib>

// The coordinator owns every eval() and advances the physical oscillator in
// both directions. CPU and SPI state machines observe pins; neither creates
// a replacement clock.
void rtl_model_init( void )
{
    rtl_interface_init();
}

static void eval_clock_cycle_without_services( void )
{
    p_model->CLK_14M = FALSE;
    p_model->eval();
    p_model->CLK_14M = TRUE;
    p_model->eval();
}

bool_t rtl_model_step_master_edge( cpld_model_MMU_t *mmu,
                                   cpld_model_IOU_t *iou )
{
    cpld_model_t context = { mmu, iou, p_model };

    if( p_model->CLK_14M )
    {
        p_model->CLK_14M = FALSE;
        p_model->eval();
        ++mmu->master_half_edge_counter;
        memory_bus_latch( &context );
        return memory_bus_is_done( &context );
    }

    // SPI remains one event per oscillator rising edge. Its pins settle before
    // that edge and the slave latch observes the resulting RTL outputs after.
    spi_slave_process( &context );
    p_model->CLK_14M = TRUE;
    p_model->eval();

    ++mmu->master_half_edge_counter;
    ++mmu->oscillator_cycle_counter;
    memory_bus_latch( &context );
    spi_slave_latch( &context );
    return memory_bus_is_done( &context );
}

void rtl_model_step_oscillator( cpld_model_MMU_t *mmu, cpld_model_IOU_t *iou )
{
    // Preserve the historical one-rising-edge step for the central scheduler.
    // A CPU completion may return immediately after the master-falling sample,
    // leaving CLK_14M low; the next call then advances directly to rising.
    if( p_model->CLK_14M && rtl_model_step_master_edge( mmu, iou ) )
        return;
    (void)rtl_model_step_master_edge( mmu, iou );
}

void rtl_model_reset( cpld_data_t *cpld_data, cpld_mode_t mode )
{
    *cpld_data = {};
    cpld_data->mode = mode;
    p_model->CLK_14M = FALSE;
    p_model->MODE_SEL = mode;
    p_model->DMA_N = TRUE;
    p_model->RESET = FALSE;
    p_model->ADDR = 0xFFFF;
    p_model->spi_cs = TRUE;
    p_model->spi_clk = FALSE;
    p_model->spi_mosi = FALSE;
    p_model->CPU_RW = TRUE;
    p_model->DATA = 0;
    p_model->eval();

    cpld_model_t context = { &cpld_data->MMU, &cpld_data->IOU, p_model };
    memory_bus_reset( &context );
    spi_slave_reset( &context );

    // Preserve the real external reset clocks used by the existing SPI
    // synchronizer, then run four complete generated PHI_0 periods while
    // RESET is asserted. No internal register is forced by the host.
    for( int i = 0; i < 2; ++i )
    {
        p_model->spi_clk = TRUE;
        p_model->eval();
        p_model->spi_clk = FALSE;
        p_model->eval();
    }
    for( unsigned cycle = 0; cycle < 56; ++cycle )
    {
        eval_clock_cycle_without_services();
        ++cpld_data->MMU.oscillator_cycle_counter;
    }

    p_model->CLK_14M = FALSE;
    p_model->eval();
    p_model->RESET = TRUE;
    p_model->eval();
    rtl_interconnect_capture( &context );
}

bool_t rtl_model_iterate( uint32_t address, bool_t cpu_rw, uint8_t data_in,
                          cpld_model_MMU_t *mmu, cpld_model_IOU_t *iou )
{
    cpld_model_t context = { mmu, iou, p_model };
    mmu->cpu_bus_valid = FALSE;

    // A CPU request without RESET and DMA grant is not a physical bus cycle.
    // Leave the generated clock free-running and report no transaction.
    if( !p_model->RESET || !p_model->DMA_N )
    {
        memory_bus_cancel( &context );
        mmu->cpu_address = address & 0x0FFFF;
        mmu->cpu_rw = cpu_rw;
        mmu->data_in = data_in;
        p_model->ADDR = mmu->cpu_address;
        p_model->CPU_RW = cpu_rw;
        p_model->DATA = static_cast<uint8_t>( data_in ^ 0xFFu );
        mmu->cpu_driver_valid = FALSE;
        p_model->eval();
        cpu_bus_capture( &context );
        rtl_interconnect_capture( &context );
        return FALSE;
    }

    // PHI2_O is the physical CPU grant. With DMA_N asserted it follows the
    // free-running internal phase, so request setup waits for a real low
    // phase before driving address, direction and write data.
    unsigned low_phase_wait = 0;
    while( p_model->PHI2_O && low_phase_wait < 14 )
    {
        rtl_model_step_oscillator( mmu, iou );
        ++low_phase_wait;
        if( !p_model->RESET || !p_model->DMA_N )
        {
            memory_bus_cancel( &context );
            return FALSE;
        }
    }
    if( p_model->PHI2_O )
    {
        std::fprintf( stderr, "CLK_14M watchdog: PHI2_O did not enter its low phase\n" );
        std::abort();
    }

    cpu_bus_request( &context, address, cpu_rw, data_in );

    // A normal request reaches PHI2_O rising/falling edges and a PH3-active
    // read snapshot within one 14-cycle CPU period. Two periods bound
    // unexpected ownership/clock changes while leaving ample margin.
    for( unsigned cycle = 0; cycle < 28 && !memory_bus_is_done( &context ); ++cycle )
    {
        if( !p_model->RESET || !p_model->DMA_N )
        {
            memory_bus_cancel( &context );
            cpu_bus_capture( &context );
            rtl_interconnect_capture( &context );
            return FALSE;
        }
        rtl_model_step_oscillator( mmu, iou );
    }

    if( !memory_bus_is_done( &context ) )
    {
        std::fprintf( stderr, "CLK_14M watchdog: CPU request missed PHI2_O rise/fall\n" );
        std::abort();
    }

    // The CPU core is acknowledged only after the generated falling edge has
    // evaluated all RTL write and soft-switch side effects.
    memory_bus_ack( &context );
    ++mmu->clock_counter;
    return mmu->cpu_bus_valid;
}
