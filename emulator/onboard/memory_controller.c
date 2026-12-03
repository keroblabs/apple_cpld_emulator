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

static void invalid_bus( const cpld_data_t *cpld, uint32_t cpu_address,
                         const char *reason )
{
    const cpld_model_MMU_t *mmu = &cpld->MMU;
    fprintf( stderr,
             "Invalid physical DATA bus (%s) mode=%s CPU=$%04X physical=$%05X "
             "phase=%u RESET=%u DMA_N=%u CPU_RW=%u RAM_EN_N=%u ROM_EN_N=%u "
             "BUS_RD_N=%u BUS_WR_N=%u DATA_EN_N=%u CPLD_OE=%02X drivers="
             "CPU:%u SRAM:%u FLASH:%u CPLD:%u EXT:%u(owner=%u) "
             "values CPU=%02X SRAM=%02X FLASH=%02X CPLD=%02X EXT=%02X\n",
             reason,
             cpld->mode == CPLD_MODE_INTEGRATED ? "integrated" : "desktop",
             (unsigned)cpu_address, (unsigned)mmu->mem_address,
             mmu->phi_0, mmu->reset_n, mmu->dma_n, mmu->cpu_rw,
             mmu->ram_en_n, mmu->rom_en_n, mmu->bus_rd_n, mmu->bus_wr_n,
             cpld->IOU.data_en_n, mmu->cpld_driver_enable,
             mmu->cpu_driver_valid, mmu->ram_driver_valid,
             mmu->rom_driver_valid, mmu->cpld_driver_valid,
             mmu->external_driver_valid, mmu->external_driver_owner,
             mmu->cpu_driver_data, mmu->ram_driver_data, mmu->rom_driver_data,
             mmu->cpld_driver_data, mmu->external_driver_data );
    abort();
}

void memory_controller_validate( cpld_data_t *cpld, uint32_t cpu_address )
{
    cpld_model_MMU_t *mmu = &cpld->MMU;
    const bool_t ram_selected = !mmu->ram_en_n;
    const bool_t rom_selected = !mmu->rom_en_n;
    const bool_t iou_selected = !cpld->IOU.data_en_n;
    const bool_t memory_read = !mmu->bus_rd_n;
    const bool_t memory_write = !mmu->bus_wr_n;

    mmu->ram_driver_valid = ram_selected && memory_read;
    mmu->rom_driver_valid = rom_selected && memory_read;
    mmu->ram_driver_data = 0;
    mmu->rom_driver_data = 0;
    if( mmu->ram_driver_valid && mmu->mem_address < RAM_MEMORY_SIZE )
        mmu->ram_driver_data = ram_memory[ mmu->mem_address ];
    if( mmu->rom_driver_valid && mmu->mem_address < ROM_BACKING_SIZE )
        mmu->rom_driver_data = rom_backing_read( mmu->mem_address, NULL );

    // Preserve the a05aead exclusive logical-select and strobe guards.
    if( ram_selected + rom_selected + iou_selected > 1 ||
        ( memory_read && !ram_selected && !rom_selected ) ||
        ( memory_write && ( !ram_selected || memory_read ) ) )
    {
        invalid_bus( cpld, cpu_address, "invalid logical select or memory strobe" );
    }

    if( mmu->cpld_driver_enable != 0 && mmu->cpld_driver_enable != 0xFF )
    {
        invalid_bus( cpld, cpu_address, "partial split-inout output enable" );
    }

    const bool_t expected_cpld_drive = iou_selected && mmu->cpu_rw &&
                                       mmu->cpu_bus_valid;
    if( mmu->cpld_driver_valid != expected_cpld_drive )
    {
        invalid_bus( cpld, cpu_address,
                     mmu->cpld_driver_valid ? "CPLD drove outside a granted IOU read"
                                            : "selected IOU read has no CPLD driver" );
    }

    if( ( ram_selected && ( memory_read || memory_write ) &&
          mmu->mem_address >= RAM_MEMORY_SIZE ) ||
        ( mmu->rom_driver_valid && mmu->mem_address >= ROM_BACKING_SIZE ) )
    {
        invalid_bus( cpld, cpu_address, "selected memory driver address is out of range" );
    }

    const unsigned drivers = mmu->cpu_driver_valid + mmu->ram_driver_valid +
                             mmu->rom_driver_valid + mmu->cpld_driver_valid +
                             mmu->external_driver_valid;
    if( drivers > 1 )
    {
        invalid_bus( cpld, cpu_address, "multiple physical DATA drivers" );
    }
}

uint8_t memory_controller_access( void *p_cpld, uint32_t cpu_address, uint8_t data_in )
{
    cpld_data_t *cpld = p_cpld;
    cpld_model_MMU_t *mmu = &cpld->MMU;
    const bool_t ram_selected = !mmu->ram_en_n;
    const bool_t rom_selected = !mmu->rom_en_n;
    const bool_t memory_read = !mmu->bus_rd_n;
    const bool_t memory_write = !mmu->bus_wr_n;

    memory_controller_validate( cpld, cpu_address );

    uint8_t data_out = 0;

    if( memory_write )
    {
        ram_memory[ mmu->mem_address ] = data_in;
    }
    if( memory_read && ram_selected )
    {
        mmu->ram_driver_data = ram_memory[ mmu->mem_address ];
        data_out |= mmu->ram_driver_data;
    }
    if( memory_read && rom_selected )
    {
        mmu->rom_driver_data = rom_backing_read_traced( cpu_address, mmu->mem_address,
                                                        mmu->rom_en_n );
        data_out |= mmu->rom_driver_data;
    }
    if( mmu->cpld_driver_valid ) data_out |= mmu->cpld_driver_data;

    return data_out;
}
