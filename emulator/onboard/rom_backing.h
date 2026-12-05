#ifndef rom_backing_h
#define rom_backing_h

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Historical 128 KiB image-export layout. This is preparation/export data,
// not a runtime memory device; Phase 1 seeds the lower 64 KiB into SRAM once.
#define ROM_BACKING_SIZE 0x20000u
#define ROM_SYSTEM_BASE  0x08000u
#define ROM_SYSTEM_SIZE  0x08000u
#define ROM_SLOT_SIZE    0x01000u

// Writable, zero-initialized ROM_SLOT_SIZE-byte assembly destination for
// external slots 1, 2, 4, 5, 6 and 7. Other slot numbers return NULL.
// Populate before rom_backing_init(), which publishes the slot images into
// the temporary Phase 1 preload image. Do not modify buffers during CPU execution.
uint8_t *rom_backing_slot_buffer( unsigned slot );

// Populate the export image from the fixed Apple ROM and runtime slot arrays.
// Reinitialization preserves the assembled slot images.
void rom_backing_init( void );

// Export the populated backing in physical address order. Returns -1 on error.
int rom_backing_write_image( const char *path );

// Read the prepared export image for initialization, parity checks or export.
// CPU transactions never call this function.
uint8_t rom_backing_read( uint32_t phys_addr, int *out_of_bounds );

#ifdef __cplusplus
}
#endif

#endif /* rom_backing_h */
