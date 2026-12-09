#ifndef memory_controller_h
#define memory_controller_h

#ifdef __cplusplus
extern "C" {
#endif

//////////////////////////////////////////////////////////////////////////////////////

#include "board.h"

//////////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////////

void memory_controller_init( void );

// Apply one SRAM write at the physical CE/WE termination edge observed by
// the oscillator scheduler. The caller supplies only the connected pins'
// translated address and valid CPU DATA byte; no host-side decode occurs.
bool_t memory_controller_commit_write( uint32_t physical_address,
                                       uint8_t data );
uint64_t memory_controller_write_commit_count( void );

// Read-only debugger inspection of the physical SRAM model. This does not
// participate in CPU transactions or memory selection.
bool_t memory_controller_inspect_physical( uint32_t physical_address,
                                           uint8_t * value_out );

// Check the sampled physical board drivers and bounds without mutating a
// device.  The coordinator runs this before observers or peripheral callbacks.
void memory_controller_validate( cpld_data_t * p_cpld, uint32_t cpu_address );

// Use the sampled chip enables and strobes, plus the independent IOU data pins.
uint8_t memory_controller_access( void * p_cpld, uint32_t cpu_address, uint8_t data_in );

//////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* memory_controller_h */
