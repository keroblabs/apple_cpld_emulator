#ifndef _filesys_driver_h_
#define _filesys_driver_h_

//////////////////////////////////////////////////////////////////////////////////////

#include "types.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

//////////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////////

enum
{
	Disc_Mode_Read,
	Disc_Mode_Write,
	Disc_Mode_Append,
	Disc_Mode_Size,
	Disc_Mode_Remove
};

//////////////////////////////////////////////////////////////////////////////////////

void filesys_drv_init( void );
uint32_t filesys_drv_image_access( const char * handler, uint8_t mode, uint32_t pos, uint8_t * buffer, uint32_t size );

// Resolve a source-tree relative path from the detected project root. Firmware
// assembly sources live beside images/, not underneath the image root.
bool_t filesys_drv_project_file_path( const char * relative_path,
                                      char * resolved_path,
                                      size_t resolved_size );

// Strict existing-image operations used by the IOMEM hard-drive service.
// Unlike the legacy generic write mode, these calls never create or truncate.
// A reported short write may have changed the transferred prefix; writes are
// checked but are not host-filesystem transactions with atomic rollback.
typedef enum
{
    FILESYS_DRV_OK = 0,
    FILESYS_DRV_NOT_FOUND,
    FILESYS_DRV_WRITE_PROTECTED,
    FILESYS_DRV_INVALID_ARGUMENT,
    FILESYS_DRV_SHORT_IO,
    FILESYS_DRV_IO_ERROR
} filesys_drv_result_t;

filesys_drv_result_t filesys_drv_image_access_checked( const char * handler,
                                                       uint8_t mode,
                                                       uint32_t pos,
                                                       uint8_t * buffer,
                                                       uint32_t size,
                                                       uint32_t * transferred );
filesys_drv_result_t filesys_drv_image_is_writable( const char * handler, bool_t * writable );

#ifdef FILESYS_DRV_TEST
bool_t filesys_drv_test_set_root( const char * root );
void filesys_drv_test_limit_next_read( uint32_t max_bytes );
void filesys_drv_test_limit_next_write( uint32_t max_bytes );
#endif

#ifdef __cplusplus
}
#endif

//////////////////////////////////////////////////////////////////////////////////////

#endif // _input_driver_h_
