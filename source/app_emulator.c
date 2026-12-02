#include "graphics.h"
#include "draw.h"
#include "rtl_model.h"

#include "board.h"
#include "keyboard_controller.h"
#include "sw_switch.h"
#include "input_drv.h"
#include "drivers.h"
#include "t_threads.h"
#include "heap_mngr.h"
#include "timer.h"
//#include "rtl_self_test.h"

#include "sdl_main.h"
#include "rtl_video.h"

#include "rom_backing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

////////////////////////////////////////////////////////////////////////

static void * video_thread;

////////////////////////////////////////////////////////////////////////

static void video_thread_handler( void )
{
    rtl_video_t  rtl_video;

    video_rtl_init( &rtl_video, TRUE );

    while( sdl_is_running() )
    {
        video_rtl_dma_pixels( &rtl_video );
        //tthread_sleep_usecs( 1 );
    }
}

int main( int argc, char **argv )
{
    const char *rom_output_path = NULL;
    cpld_mode_t mode = CPLD_MODE_INTEGRATED;
    bool_t disk_ii = FALSE;
    for( int arg = 1; arg < argc; ++arg )
    {
        if( strcmp( argv[arg], "--desktop" ) == 0 )
        {
            mode = CPLD_MODE_DESKTOP;
        }
        else if( strcmp( argv[arg], "--disk-ii" ) == 0 )
        {
            disk_ii = TRUE;
        }
        else if( strcmp( argv[arg], "-w" ) == 0 && !rom_output_path &&
                 arg + 1 < argc && argv[arg + 1][0] != '\0' )
        {
            rom_output_path = argv[++arg];
        }
        else
        {
            fprintf( stderr, "Usage: %s [--desktop [--disk-ii]] [-w IMAGEFILE]\n", argv[0] );
            return EXIT_FAILURE;
        }
    }
    if( disk_ii && mode != CPLD_MODE_DESKTOP )
    {
        fprintf( stderr, "--disk-ii requires --desktop\n" );
        return EXIT_FAILURE;
    }

    rtl_model_init();
    timer_Init();
    
    graphics_init();
    graphics_init_auto_vsync();

    // before board init, run self-test
    //rtl_self_test_run();

    // initialize board
    input_drv_init();
    if (!board_startup(mode, disk_ii))
    {
        fprintf(stderr, "Board startup failed before ROM export and CPU execution.\n");
        lcd_driver_deinit();
        heap_mngr_deinit();
        return EXIT_FAILURE;
    }
    if( rom_output_path )
    {
        if( rom_backing_write_image( rom_output_path ) != 0 )
        {
            fprintf( stderr, "Cannot write ROM image '%s'.\n", rom_output_path );
            lcd_driver_deinit();
            heap_mngr_deinit();
            return EXIT_FAILURE;
        }
        printf( "Wrote ROM image '%s' (%u bytes)\n", rom_output_path, ROM_BACKING_SIZE );
    }
    video_thread = tthread_create( video_thread_handler );

    while( sdl_is_running() )
    {
        graphics_process();
        board_execute();
        input_drv_process();
        keyboard_controller_process();
        mouse_driver_process();
        //system_Events();
    }

    tthread_sleep_ms( 1000 );
    lcd_driver_deinit();
    heap_mngr_deinit();
    return EXIT_SUCCESS;
}
