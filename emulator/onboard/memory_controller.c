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
    const bool_t ram_selected = !mmu->ram_en_n;
    const bool_t rom_selected = !mmu->rom_en_n;
    const bool_t iou_selected = !cpld->IOU.data_en_n;
    const bool_t memory_read = !mmu->bus_rd_n;
    const bool_t memory_write = !mmu->bus_wr_n;
    // BUS_RD_N wires to SRAM/flash OE. The IOU uses DATA_EN_N and CPU R/W.
    const bool_t iou_read = mmu->cpu_rw && iou_selected;

    // A single chip select may remain active with both memory strobes idle.
    if( ram_selected + rom_selected + iou_selected > 1 ||
        ( memory_read && !ram_selected && !rom_selected ) ||
        ( memory_write && ( !ram_selected || memory_read ) ) )
    {
        fprintf( stderr, "Invalid onboard chip select or strobe at $%04X (RAM_EN_N=%u ROM_EN_N=%u "
                 "BUS_RD_N=%u BUS_WR_N=%u DATA_EN_N=%u CPU_RW=%u)\n",
                 (unsigned)cpu_address, mmu->ram_en_n, mmu->rom_en_n, mmu->bus_rd_n,
                 mmu->bus_wr_n, cpld->IOU.data_en_n, mmu->cpu_rw );
        abort();
    }

    uint8_t data_out = 0;

    if( memory_write )
    {
        ram_memory[ mmu->mem_address ] = data_in;
    }
    if( memory_read && ram_selected )
    {
        data_out |= ram_memory[ mmu->mem_address ];
    }
    if( memory_read && rom_selected )
    {
        data_out |= rom_backing_read_traced( cpu_address, mmu->mem_address, mmu->rom_en_n );
    }
    data_out |= iou_read ? cpld->IOU.data_bus : 0;

    return data_out;
}
