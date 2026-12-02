#include "sw_switch.h"
#include "mmu_controller.h"
#include "t_threads.h"
#include "char_map.h"

//////////////////////////////////////////////////////////////////////////////////////

typedef struct ram_aux_main_data_t_
{
    uint32_t input_address;
    uint32_t physical_address;

    uint8_t data_in;
    bool_t is_read;

} mmu_data_t;

//////////////////////////////////////////////////////////////////////////////////////

static io_addr_t p_io_read[256];
static io_addr_t p_io_write[256];

// The display mirror retains MAIN and standard AUX0 only. Extended AUX banks
// are physical memory for the CPU and never replace video storage.
static uint8_t video_ram_memory[MEMORY_AUX_BANK * 2];

static void * vram_mutex;

//////////////////////////////////////////////////////////////////////////////////////

#include "memory_map.h"

//////////////////////////////////////////////////////////////////////////////////////

static uint8_t dummy_io( uint8_t address, uint8_t null1, bool_t is_write )
{
    return 0;
}

static void memory_io_space( bool_t * ram_switch, mmu_data_t * mmu )
{
    if( mmu->is_read == TRUE )
    {
        (void)p_io_read[ mmu->input_address & 0x0FF ]( ( uint8_t )( mmu->input_address & 0x0FF ), 0, FALSE );
    }
    else
    {
        p_io_write[ mmu->input_address & 0x0FF ]( ( uint8_t )( mmu->input_address & 0x0FF ), mmu->data_in, TRUE );
    }
}

static void memory_map_unused( bool_t * ram_switch, mmu_data_t * mmu )
{
}

static bool_t memory_is_video_bank( const mmu_data_t *mmu )
{
    return ( mmu->physical_address >> 16 ) <= 1u;
}

static bool_t memory_is_aux0_bank( const mmu_data_t *mmu )
{
    return ( mmu->physical_address >> 16 ) == 1u;
}

static void memory_map_lores( bool_t * ram_switch, mmu_data_t * mmu )
{
    (void)ram_switch;
    if( !memory_is_video_bank( mmu ) ) return;

    uint32_t ram_address = ( ( mmu->input_address & 0x0FFFF ) << 1 ) |
                           ( memory_is_aux0_bank( mmu ) ? 0x01 : 0x00 );
    if( mmu->is_read == FALSE )
    {
        video_ram_memory[ ram_address ] = mmu->data_in;
    }
}

static void memory_map_lores2( bool_t * ram_switch, mmu_data_t * mmu )
{
    (void)ram_switch;
    if( !memory_is_video_bank( mmu ) ) return;

    uint32_t ram_address = ( ( mmu->input_address & 0x0FFFF ) << 1 ) |
                           ( memory_is_aux0_bank( mmu ) ? 0x01 : 0x00 );

    if( mmu->is_read == FALSE )
    {
        video_ram_memory[ ram_address ] = mmu->data_in;
    }
}

static void memory_map_hires( bool_t * ram_switch, mmu_data_t * mmu )
{
    (void)ram_switch;
    if( !memory_is_video_bank( mmu ) ) return;

    uint32_t ram_address = ( ( mmu->input_address & 0x0FFFF ) << 1 ) |
                           ( memory_is_aux0_bank( mmu ) ? 0x01 : 0x00 );
    if( mmu->is_read == FALSE )
    {
        video_ram_memory[ ram_address ] = mmu->data_in;
    }
}

static void memory_map_hires2( bool_t * ram_switch, mmu_data_t * mmu )
{
    (void)ram_switch;
    if( !memory_is_video_bank( mmu ) ) return;

    uint32_t ram_address = ( ( mmu->input_address & 0x0FFFF ) << 1 ) |
                           ( memory_is_aux0_bank( mmu ) ? 0x01 : 0x00 );

    if( mmu->is_read == FALSE )
    {
        video_ram_memory[ ram_address ] = mmu->data_in;
    }
}

uint16_t mmu_controller_read_16( uint32_t address )
{
    tthread_mutex_lock( vram_mutex );

    uint16_t * video_ram_16 = ( uint16_t * )video_ram_memory;
    uint16_t ret = video_ram_16[ address & 0x0FFFF ];
    
    tthread_mutex_unlock( vram_mutex );
    return ret;
}

void mmu_controller_set_io_handler( uint8_t page, io_addr_t io_read, io_addr_t io_write )
{
    if( ( io_read == NULL ) && ( io_write == NULL ) )
    {
        io_write = dummy_io;
        io_read = dummy_io;
    }

    if( io_read != NULL ) p_io_read[ page ] = ( io_addr_t )io_read;
    if( io_write != NULL ) p_io_write[ page ] = ( io_addr_t )io_write;
}

uint8_t mmu_controller_read_sw_switch( uint16_t index )
{
    uint8_t ret;
    tthread_mutex_lock( vram_mutex );
    ret = SW_SWITCH( index );
    tthread_mutex_unlock( vram_mutex );

    return ret;
}

void mmu_controller_access( uint16_t address, uint8_t data_in, bool_t is_read,
                            uint32_t physical_address )
{
    mmu_data_t mmu;
    bool_t * p_sw_ram;
    uint32_t sw_ram = is_read ? SW_RAMRD : SW_RAMWR;

    mmu.input_address = address;
    mmu.physical_address = physical_address;
    mmu.data_in = data_in;
    mmu.is_read = is_read;

    tthread_mutex_lock( vram_mutex );

    if( sw_ram == SW_RAMRD )
    {
        p_sw_ram = &SW_SWITCH(SW_RAMRD);
    }
    else if( sw_ram == SW_RAMWR )
    {
        p_sw_ram = &SW_SWITCH(SW_RAMWR);
    }
    else
    {
        tthread_mutex_unlock( vram_mutex );
        return;
    }

    ram_map[ ( address & 0x0FF00 ) >> 8 ]( p_sw_ram, &mmu );
    tthread_mutex_unlock( vram_mutex );
}

void mmu_controller_init( void )
{
    vram_mutex = tthread_mutex_init();

    // reset all memory
    for( int counter = 0; counter < 256; counter++ )
    {
        p_io_read[counter] = dummy_io;
        p_io_write[counter] = dummy_io;
    }    

    sw_switch_init();

    // reset main memory
    memset( &video_ram_memory[0], 0xA0, ( 64 * 1024 ) );

    // reset aux memory
    memset( &video_ram_memory[( 64 * 1024 )], 0xA0, ( 64 * 1024 ) );    
}
