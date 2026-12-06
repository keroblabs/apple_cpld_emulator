#ifndef iomem_controller_h
#define iomem_controller_h

#ifdef __cplusplus
extern "C" {
#endif

//////////////////////////////////////////////////////////////////////////////////////

#include "board.h"

//////////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////////

typedef uint16_t (*iomem_start_func_t)( uint8_t opcode );
typedef void (*iomem_data_rx_func_t)( uint8_t * request, uint16_t size );
typedef bool_t (*iomem_data_tx_func_t)( uint8_t * next_byte );

typedef struct iomem_cmd_t_
{
    uint8_t command;
    iomem_start_func_t start_func;
    iomem_data_rx_func_t data_rx_func;
    iomem_data_tx_func_t data_tx_func;
    struct iomem_cmd_t_ * p_next;
} iomem_cmd_t;

void iomem_controller_init( void );
// Reset active protocol state after the Apple/RTL mailbox has also been reset.
// Registered static-lifetime command descriptors remain registered.
void iomem_controller_reset( void );
bool_t iomem_controller_is_faulted( void );
bool_t iomem_register_command( iomem_cmd_t * descriptor );
void iomem_controller_process( void );

#ifdef IOMEM_CONTROLLER_TEST
uint32_t iomem_controller_test_timeout_remaining( void );
void iomem_controller_test_override_ack( uint8_t ack );
void iomem_controller_test_clear_ack_override( void );
void iomem_controller_test_delay_next_response( uint32_t service_cycles );
#endif

//////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* iomem_controller_h */
