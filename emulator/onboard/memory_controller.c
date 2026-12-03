#include "memory_controller.h"
#include "rtl_model.h"
#include "rom_backing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

//////////////////////////////////////////////////////////////////////////////////////

static uint8_t ram_memory[ RAM_MEMORY_SIZE ];

//////////////////////////////////////////////////////////////////////////////////////

void memory_controller_init( void )
{
    rom_backing_init();
    memset( ram_memory, 0xA0, RAM_MEMORY_SIZE );
}

uint8_t memory_controller_access( void *p_cpld, uint32_t cpu_address, uint8_t data_in )
{
    const cpld_data_t *cpld = p_cpld;
    const cpld_model_MMU_t *mmu = &cpld->MMU;
    const bool_t memory_read = !mmu->bus_rd_n;
    const bool_t memory_write = !mmu->bus_wr_n;
    const bool_t ram_read = memory_read && !mmu->ram_en_n;
    const bool_t rom_read = memory_read && !mmu->rom_en_n;
    // BUS_RD_N wires to SRAM/flash OE. The IOU uses DATA_EN_N and CPU R/W.
    const bool_t iou_read = mmu->cpu_rw && !cpld->IOU.data_en_n;

    if( ram_read + rom_read + iou_read > 1 ||
        ( memory_write && ( memory_read || !mmu->rom_en_n || iou_read ) ) )
    {
        fprintf( stderr, "Conflicting onboard bus pins at $%04X (RAM_EN_N=%u ROM_EN_N=%u "
                 "BUS_RD_N=%u BUS_WR_N=%u DATA_EN_N=%u CPU_RW=%u)\n",
                 (unsigned)cpu_address, mmu->ram_en_n, mmu->rom_en_n, mmu->bus_rd_n,
                 mmu->bus_wr_n, cpld->IOU.data_en_n, mmu->cpu_rw );
        abort();
    }

    if( memory_write && !mmu->ram_en_n )
    {
        ram_memory[ mmu->mem_address ] = data_in;
    }
    if( ram_read )
    {
        return ram_memory[ mmu->mem_address ];
    }
    if( rom_read )
    {
        return rom_backing_read_traced( cpu_address, mmu->mem_address, mmu->rom_en_n );
    }
    return iou_read ? cpld->IOU.data_bus : 0;
}
