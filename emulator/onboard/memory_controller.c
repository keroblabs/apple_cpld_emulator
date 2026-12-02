#include "memory_controller.h"
#include "rtl_model.h"
#include "rom_backing.h"
#include <string.h>

//////////////////////////////////////////////////////////////////////////////////////

static uint8_t ram_memory[ RAM_MEMORY_SIZE ];

//////////////////////////////////////////////////////////////////////////////////////

static bool_t board_read_memory( cpld_data_t *cpld, uint32_t cpu_address,
                                 uint8_t *data_out )
{
    if( !cpld->MMU.bus_rd_n && !cpld->MMU.ram_en_n )
    {
        *data_out = ram_memory[ cpld->MMU.mem_address ];
        return TRUE;
    }

    if( !cpld->MMU.bus_rd_n && !cpld->MMU.rom_en_n )
    {
        // ROM_EN_N is the sole physical flash CE for Apple and integrated
        // slot ROM reads. Legacy card strobes never select this backing.
        *data_out = rom_backing_read_traced( cpu_address,
                                             cpld->MMU.mem_address,
                                             cpld->MMU.rom_en_n );
        return TRUE;
    }

    return FALSE;
}

static void board_write_memory( cpld_data_t *cpld, uint8_t data_xfer )
{
    if( !cpld->MMU.bus_wr_n && !cpld->MMU.ram_en_n )
    {
        ram_memory[ cpld->MMU.mem_address ] = data_xfer;
    }
}

void memory_controller_init( void )
{
    rom_backing_init();
    memset( ram_memory, 0xA0, RAM_MEMORY_SIZE );
}

uint8_t memory_controller_access( void *p_cpld, uint32_t cpu_address,
                                  bool_t is_read, uint8_t data_in )
{
    uint8_t data_out = 0;
    cpld_data_t *cpld = ( cpld_data_t * )p_cpld;

    // Memory operations are selected by the sampled RTL strobe and chip select.
    (void)is_read;
    if( !board_read_memory( cpld, cpu_address, &data_out ) )
        board_write_memory( cpld, data_in );

    data_out |= cpld->IOU.data_bus;
    return data_out;
}
