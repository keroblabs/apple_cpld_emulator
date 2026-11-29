#include "embedded.h"
#include "filesys_drv.h"

//////////////////////////////////////////////////////////////////////////////////////

#define MAX_ASM_FILES		20
#define TEMP_BUFFER_SIZE	512

//////////////////////////////////////////////////////////////////////////////////////

typedef struct
{
	int pointer;
	const char * filename;
    uint8_t * buffer;
    uint16_t max_index;

} source_entry_t;

//static int pointer;
char * filename;

static source_entry_t source_list[MAX_ASM_FILES];
static source_entry_t output_file;

static uint8_t temp_binary[TEMP_BUFFER_SIZE];
static int temp_index;

static uint16_t buffer_index;

//////////////////////////////////////////////////////////////////////////////////////

void print_log(char *s)
{
	// print log (always defined, empty if not needed)
    printf( s );
}

int open_file( char * name )
{
	// open input source file
	int i;

	for( i = 0; i < MAX_ASM_FILES; i++ )
	{
		if( ( source_list[i].filename != NULL ) &&
			( strcmp( name, source_list[i].filename ) == 0 ) )
		{
			source_list[i].pointer = 0;
			if( filesys_drv_image_access( name, Disc_Mode_Size, 0, NULL, 0 ) == 0 ) return -1;
			return i;
		}
	}

	return -1;
}

int read_char( int index )
{
	// get one character
	uint8_t ret;
	if( filesys_drv_image_access( source_list[index].filename, Disc_Mode_Read, source_list[index].pointer, &ret, 1 ) == 0 ) return -1;
	source_list[index].pointer++;
	return (int)ret;
}

void unget_char( int index )
{
	// move back one character
	//ungetc( data, handler_list[index] );
	source_list[index].pointer--;
}

int write_file( unsigned char data )
{
	// write compiled byte
    if( output_file.filename != NULL )
    {
        temp_binary[temp_index++] = data;

        if( temp_index >= TEMP_BUFFER_SIZE )
        {
            filesys_drv_image_access( output_file.filename, Disc_Mode_Write, output_file.pointer, temp_binary, TEMP_BUFFER_SIZE );
            output_file.pointer += TEMP_BUFFER_SIZE;
            temp_index = 0;
        }
    }
    else
    {
        if( buffer_index >= output_file.max_index ) return -1;
        output_file.buffer[ buffer_index++ ] = ( uint8_t )data;
    }

	return 1;
}

void close_file( int index )
{
	// close input source file
}

const file_hdl_t file_handler = 
{
	open_file,
	read_char,
	unget_char,
	write_file,
	close_file,
};

int assembler_to_mem( const char ** filelist, int total_files, uint8_t * bin_buffer, uint16_t max_size )
{
    int i;
    int ret;

    memset( source_list, 0x00, sizeof( source_list ) );

    for( i = 0; i < total_files; i++ )
    {
        source_list[i].filename = filelist[i];
        source_list[i].pointer = 0;
    }

    output_file.filename = NULL;
    output_file.buffer   = bin_buffer;
    output_file.pointer  = 0;
    output_file.max_index = max_size;
    
    ret = assembler_embedded( filelist, total_files, ( file_hdl_t * )&file_handler, print_log, NULL );

    return ret;
}

int assembler( const char ** filelist, int total_files, char * output )
{
	int i;
	int ret;

	memset( source_list, 0x00, sizeof( source_list ) );

	for( i = 0; i < total_files; i++ )
	{
		source_list[i].filename = filelist[i];
		source_list[i].pointer = 0;
	}

	output_file.filename = output;
	output_file.pointer  = 0;
    output_file.buffer   = NULL;
	temp_index = 0;

	ret = assembler_embedded( filelist, total_files, ( file_hdl_t * )&file_handler, print_log, NULL );

	if( temp_index != 0 )
	{
        filesys_drv_image_access( output_file.filename, Disc_Mode_Write, output_file.pointer, temp_binary, temp_index );
	}

	return ret;
}
