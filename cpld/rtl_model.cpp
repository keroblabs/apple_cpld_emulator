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

void rtl_model_step_oscillator( cpld_model_MMU_t *mmu, cpld_model_IOU_t *iou )
{
    cpld_model_t context = { mmu, iou, p_model };

    // Keep request pins stable for a complete low master-clock phase before
    // the next CLK_14M rising edge. The SPI model is another external device;
    // its pin transitions are scheduled from oscillator time, independently
    // of the CPU bus phase.
    p_model->CLK_14M = FALSE;
    spi_slave_process( &context );
    p_model->eval();

    p_model->CLK_14M = TRUE;
    p_model->eval();

    ++mmu->oscillator_cycle_counter;
    memory_bus_latch( &context );
    spi_slave_latch( &context );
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
        mmu->cpu_address = address & 0x0FFFF;
        mmu->cpu_rw = cpu_rw;
        mmu->data_in = data_in;
        p_model->ADDR = mmu->cpu_address;
        p_model->CPU_RW = cpu_rw;
        if( !cpu_rw )
            p_model->DATA = data_in;
        p_model->eval();
        cpu_bus_capture( &context );
        rtl_interconnect_capture( &context );
        return FALSE;
    }

    // PHIO_0 is the physical CPU grant. With DMA_N asserted it follows the
    // free-running internal phase, so request setup waits for a real low
    // phase before driving address, direction and write data.
    unsigned low_phase_wait = 0;
    while( p_model->PHIO_0 && low_phase_wait < 14 )
    {
        rtl_model_step_oscillator( mmu, iou );
        ++low_phase_wait;
        if( !p_model->RESET || !p_model->DMA_N )
            return FALSE;
    }
    if( p_model->PHIO_0 )
    {
        std::fprintf( stderr, "CLK_14M watchdog: PHIO_0 did not enter its low phase\n" );
        std::abort();
    }

    cpu_bus_request( &context, address, cpu_rw, data_in );

    // A normal request reaches PHIO_0 rising and falling edges within one
    // 14-cycle CPU period. Two periods bound unexpected ownership/clock
    // changes while leaving ample margin for the generated /14 phase.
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
        std::fprintf( stderr, "CLK_14M watchdog: CPU request missed PHIO_0 rise/fall\n" );
        std::abort();
    }

    // The CPU core is acknowledged only after the generated falling edge has
    // evaluated all RTL write and soft-switch side effects.
    memory_bus_ack( &context );
    ++mmu->clock_counter;
    return mmu->cpu_bus_valid;
}
