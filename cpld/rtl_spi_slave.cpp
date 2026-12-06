#include "rtl_interface.h"

// Keep the prior four scheduler ticks per half-period and nine ticks per CPU
// access relative to the generated oscillator. A PHI_0 period is fourteen
// oscillator cycles, so a serial half-period averages 56/9 CLK_14M cycles.
// This is about 1.15 MHz; HW-0015 may retime it to the qualified wire limit.
#define SPI_HALF_PERIOD_BASE 6
#define SPI_HALF_PERIOD_FRAC 2
#define SPI_HALF_PERIOD_DENOM 9
// Two reset-release edges, two toggle synchronizer edges, one status load.
#define SPI_INIT_CLOCKS 5

void spi_slave_process( cpld_model_t *context )
{
    cpld_model_IOU_t *iou = context->iou;
    rtl_model_t *rtl = context->p_model;

    if( iou->spi_slave_state == SPI_SLAVE_STATE_IDLE && iou->spi_pending )
    {
        iou->spi_data_rcvr = 0;
        iou->spi_init_clocks = SPI_INIT_CLOCKS;
        iou->spi_bit_index = 12; // 5 command/status bits + 8 data bits
        iou->spi_clock_div = 0;
        iou->spi_half_fraction = 0;
        iou->spi_half_period = SPI_HALF_PERIOD_BASE;
        iou->spi_miso_latched = 0;
        iou->spi_slave_state = SPI_SLAVE_STATE_RESET_LOW;
    }

    switch( iou->spi_slave_state )
    {
        case SPI_SLAVE_STATE_RESET_LOW:
        case SPI_SLAVE_STATE_IDLE:
        case SPI_SLAVE_STATE_DONE:
            rtl->spi_cs = TRUE;
            rtl->spi_clk = FALSE;
            rtl->spi_mosi = FALSE;
            break;

        case SPI_SLAVE_STATE_RESET_HIGH:
            // Synchronize remote toggles and load status while CS is high.
            rtl->spi_cs = TRUE;
            rtl->spi_clk = TRUE;
            rtl->spi_mosi = FALSE;
            break;

        case SPI_SLAVE_STATE_SHIFT_LOW:
            rtl->spi_cs = FALSE;
            rtl->spi_clk = FALSE;
            rtl->spi_mosi = ( iou->spi_data_send >> iou->spi_bit_index ) & 1;
            break;

        case SPI_SLAVE_STATE_SHIFT_HIGH:
            rtl->spi_cs = FALSE;
            rtl->spi_clk = TRUE;
            rtl->spi_mosi = ( iou->spi_data_send >> iou->spi_bit_index ) & 1;
            break;

        case SPI_SLAVE_STATE_WAIT_LOW:
            rtl->spi_cs = FALSE;
            rtl->spi_clk = FALSE;
            rtl->spi_mosi = FALSE;
            break;

        case SPI_SLAVE_STATE_WAIT_HIGH:
            // Retain the legacy trailing SPI clock.
            rtl->spi_cs = FALSE;
            rtl->spi_clk = TRUE;
            rtl->spi_mosi = FALSE;
            break;

        case SPI_SLAVE_STATE_CLOSE:
            rtl->spi_cs = TRUE;
            rtl->spi_clk = FALSE;
            rtl->spi_mosi = FALSE;
            break;

        default:
            iou->spi_slave_state = SPI_SLAVE_STATE_IDLE;
            break;
    }
}

// Called after eval(), so MISO and edge-triggered Verilog outputs are valid.
// Capture MISO during the low phase, BEFORE the RTL advances its shift
// register on the rising edge. Do not drop the thirteenth response bit.
void spi_slave_latch( cpld_model_t *context )
{
    cpld_model_IOU_t *iou = context->iou;
    const uint8_t state = iou->spi_slave_state;

    if( state == SPI_SLAVE_STATE_IDLE || state == SPI_SLAVE_STATE_DONE )
        return;

    if( ++iou->spi_clock_div < iou->spi_half_period )
        return;

    iou->spi_clock_div = 0;
    iou->spi_half_fraction += SPI_HALF_PERIOD_FRAC;
    if( iou->spi_half_fraction >= SPI_HALF_PERIOD_DENOM )
    {
        iou->spi_half_fraction -= SPI_HALF_PERIOD_DENOM;
        iou->spi_half_period = SPI_HALF_PERIOD_BASE + 1;
    }
    else
    {
        iou->spi_half_period = SPI_HALF_PERIOD_BASE;
    }
    switch( state )
    {
        case SPI_SLAVE_STATE_RESET_LOW:
            iou->spi_slave_state = SPI_SLAVE_STATE_RESET_HIGH;
            break;

        case SPI_SLAVE_STATE_RESET_HIGH:
            if (--iou->spi_init_clocks != 0)
                iou->spi_slave_state = SPI_SLAVE_STATE_RESET_LOW;
            else
                iou->spi_slave_state = SPI_SLAVE_STATE_SHIFT_LOW;
            break;

        case SPI_SLAVE_STATE_SHIFT_LOW:
            iou->spi_miso_latched = context->p_model->spi_miso & 1;
            iou->spi_slave_state = SPI_SLAVE_STATE_SHIFT_HIGH;
            break;

        case SPI_SLAVE_STATE_SHIFT_HIGH:
            iou->spi_data_rcvr = ( iou->spi_data_rcvr << 1 ) | iou->spi_miso_latched;
            if( iou->spi_bit_index == 0 )
            {
                iou->spi_slave_state = SPI_SLAVE_STATE_WAIT_LOW;
            }
            else
            {
                --iou->spi_bit_index;
                iou->spi_slave_state = SPI_SLAVE_STATE_SHIFT_LOW;
            }
            break;

        case SPI_SLAVE_STATE_WAIT_LOW:
            iou->spi_slave_state = SPI_SLAVE_STATE_WAIT_HIGH;
            break;

        case SPI_SLAVE_STATE_WAIT_HIGH:
            iou->spi_slave_state = SPI_SLAVE_STATE_CLOSE;
            break;

        case SPI_SLAVE_STATE_CLOSE:
            // Completion remains observable until the queue consumes it.
            iou->spi_slave_state = SPI_SLAVE_STATE_DONE;
            ++iou->spi_frame_counter;
            break;
    }
}

void spi_slave_send_data( cpld_model_t *context, uint8_t addr, uint8_t data_in )
{
    cpld_model_IOU_t *iou = context->iou;
    if( iou->spi_pending || iou->spi_slave_state != SPI_SLAVE_STATE_IDLE )
        return;

    iou->spi_data_send = ( (uint16_t)addr << 8 ) | data_in;
    iou->spi_pending = TRUE;
}

bool_t spi_slave_is_done( cpld_model_t *context )
{
    return context->iou->spi_slave_state == SPI_SLAVE_STATE_DONE;
}

uint16_t spi_slave_get_received_data( cpld_model_t *context )
{
    cpld_model_IOU_t *iou = context->iou;
    uint16_t received = iou->spi_data_rcvr;

    if( spi_slave_is_done( context ) )
    {
        iou->spi_pending = FALSE;
        iou->spi_slave_state = SPI_SLAVE_STATE_IDLE;
    }
    return received;
}

void spi_slave_reset( cpld_model_t *context )
{
    cpld_model_IOU_t *iou = context->iou;
    iou->spi_pending = FALSE;
    iou->spi_slave_state = SPI_SLAVE_STATE_IDLE;
    iou->spi_clock_div = 0;
    iou->spi_half_fraction = 0;
    iou->spi_half_period = SPI_HALF_PERIOD_BASE;
    iou->spi_miso_latched = 0;
    iou->spi_data_rcvr = 0;
    iou->spi_bit_index = 0;
    iou->spi_init_clocks = 0;
}
