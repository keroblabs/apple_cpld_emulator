#include "iomem_controller.h"

#include "spi_controller.h"

//////////////////////////////////////////////////////////////////////////////////////

#ifndef IOMEM_TIMEOUT_SERVICE_CYCLES
// Counts iomem_controller_process() calls, not tight-loop iterations. At a
// 1 MHz board service cadence this is about 100 ms; emulation slowdowns stretch
// wall-clock duration without changing the number of serviced bus cycles.
#define IOMEM_TIMEOUT_SERVICE_CYCLES 100000u
#endif

#define IOMEM_INVALID_COMMAND       0x55u
#define IOMEM_COMMAND_ACK           0x60u
#define IOMEM_MAX_REQUEST           (512u + 16u)
#define IOMEM_PENDING_TIMEOUT       IOMEM_TIMEOUT_SERVICE_CYCLES

#define IOMEM_RX_PENDING_BIT        (1u << SPI_REGISTER_APL2CTRL)
#define IOMEM_TX_PENDING_BIT        (1u << SPI_REGISTER_CTRL2APL)

typedef enum
{
    IOMEM_STATE_IDLE = 0,
    IOMEM_STATE_COMMAND,
    IOMEM_STATE_REQUEST_START,
    IOMEM_STATE_REQUEST_COLLECT,
    IOMEM_STATE_RESPONSE_NEXT,
    IOMEM_STATE_RX_POLL_ENQUEUE = 100,
    IOMEM_STATE_RX_POLL_WAIT,
    IOMEM_STATE_RX_DATA_ENQUEUE,
    IOMEM_STATE_RX_DATA_WAIT,
    IOMEM_STATE_TX_DATA_ENQUEUE = 120,
    IOMEM_STATE_TX_DATA_WAIT,
    IOMEM_STATE_TX_POLL_ENQUEUE,
    IOMEM_STATE_TX_POLL_WAIT,
    IOMEM_STATE_FAULT = 255
} iomem_state_t;

static iomem_state_t iomem_state;
static iomem_state_t iomem_resume_state;
static uint8_t iomem_command;
static uint8_t iomem_data;
static uint8_t spi_id;
static uint32_t iomem_watchdog;
static bool_t iomem_timeout_enabled;

static spi_data_t spi_response;
static uint8_t iomem_request[IOMEM_MAX_REQUEST];
static uint16_t iomem_request_index;
static uint16_t iomem_request_size;

static iomem_cmd_t *iomem_command_list;
static iomem_cmd_t *iomem_active_command;
#ifdef IOMEM_CONTROLLER_TEST
static bool_t iomem_test_ack_override;
static uint8_t iomem_test_ack_value;
static uint32_t iomem_test_response_delay;
#endif

//////////////////////////////////////////////////////////////////////////////////////

static iomem_cmd_t *iomem_find_command(uint8_t opcode)
{
    iomem_cmd_t *command = iomem_command_list;
    while (command != NULL) {
        if (command->command == opcode) return command;
        command = command->p_next;
    }
    return NULL;
}

static void iomem_set_idle(void)
{
    iomem_state = IOMEM_STATE_IDLE;
    iomem_resume_state = IOMEM_STATE_IDLE;
    iomem_timeout_enabled = FALSE;
    iomem_watchdog = 0;
    iomem_active_command = NULL;
    iomem_request_index = 0;
    iomem_request_size = 0;
}

static void iomem_enter_fault(const char *reason)
{
    if (iomem_state != IOMEM_STATE_FAULT) {
        printf("IOMEM transport fault (%s); reset the Apple/RTL mailbox and controller before retrying.\n",
               reason);
    }
    iomem_state = IOMEM_STATE_FAULT;
    iomem_timeout_enabled = FALSE;
}

static bool_t iomem_timeout_expired(void)
{
    if (!iomem_timeout_enabled) return FALSE;
    if (iomem_watchdog <= 1u) {
        iomem_enter_fault("service-cycle timeout");
        return TRUE;
    }
    iomem_watchdog--;
    return FALSE;
}

static void iomem_begin_receive(iomem_state_t resume_state, bool_t timeout_enabled)
{
    iomem_resume_state = resume_state;
    iomem_timeout_enabled = timeout_enabled;
    iomem_watchdog = timeout_enabled ? IOMEM_PENDING_TIMEOUT : 0;
    iomem_state = IOMEM_STATE_RX_POLL_ENQUEUE;
}

static void iomem_begin_transmit(uint8_t byte, iomem_state_t resume_state)
{
    iomem_data = byte;
    iomem_resume_state = resume_state;
    iomem_timeout_enabled = TRUE;
    iomem_watchdog = IOMEM_PENDING_TIMEOUT;
    iomem_state = IOMEM_STATE_TX_DATA_ENQUEUE;
}

static void iomem_start_response(void)
{
    uint8_t next_byte;

    if (iomem_active_command == NULL ||
        !iomem_active_command->data_tx_func(&next_byte)) {
        iomem_set_idle();
        return;
    }

    iomem_begin_transmit(next_byte, IOMEM_STATE_RESPONSE_NEXT);
}

static void iomem_dispatch_request(void)
{
    iomem_active_command->data_rx_func(iomem_request, iomem_request_size);
    iomem_state = IOMEM_STATE_RESPONSE_NEXT;
    iomem_timeout_enabled = FALSE;
}

//////////////////////////////////////////////////////////////////////////////////////

bool_t iomem_register_command(iomem_cmd_t *descriptor)
{
    iomem_cmd_t *tail;

    if (descriptor == NULL || descriptor->start_func == NULL ||
        descriptor->data_rx_func == NULL || descriptor->data_tx_func == NULL) {
        return FALSE;
    }

    tail = iomem_command_list;
    while (tail != NULL) {
        if (tail == descriptor || tail->command == descriptor->command) return FALSE;
        if (tail->p_next == descriptor) return FALSE;
        if (tail->p_next == NULL) break;
        tail = tail->p_next;
    }

    descriptor->p_next = NULL;
    if (tail == NULL) iomem_command_list = descriptor;
    else tail->p_next = descriptor;
    return TRUE;
}

void iomem_controller_reset(void)
{
    iomem_set_idle();
    iomem_command = 0;
    iomem_data = 0;
}

bool_t iomem_controller_is_faulted(void)
{
    return iomem_state == IOMEM_STATE_FAULT;
}

void iomem_controller_init(void)
{
    iomem_command_list = NULL;
    iomem_controller_reset();
#ifdef IOMEM_CONTROLLER_TEST
    iomem_test_ack_override = FALSE;
    iomem_test_ack_value = IOMEM_COMMAND_ACK;
    iomem_test_response_delay = 0;
#endif
}

void iomem_controller_process(void)
{
    // One budget is consumed on every service invocation during a parameter
    // byte or response-byte phase, including enqueue/backpressure and waits.
    // A phase completes or changes only after this check, so the Nth call after
    // its start faults unless the phase completed within the preceding N-1.
    if (iomem_state == IOMEM_STATE_FAULT || iomem_timeout_expired()) return;

#ifdef IOMEM_CONTROLLER_TEST
    if (iomem_state == IOMEM_STATE_RESPONSE_NEXT && iomem_test_response_delay != 0u) {
        --iomem_test_response_delay;
        return;
    }
#endif

    switch (iomem_state) {
        case IOMEM_STATE_IDLE:
            iomem_begin_receive(IOMEM_STATE_COMMAND, FALSE);
            break;

        case IOMEM_STATE_COMMAND:
            if (iomem_active_command == NULL) {
                iomem_enter_fault("command state without active descriptor");
                break;
            }
            break;

        case IOMEM_STATE_REQUEST_START:
            iomem_request_size = iomem_active_command->start_func(iomem_command);
            if (iomem_request_size == 0 || iomem_request_size > IOMEM_MAX_REQUEST) {
                iomem_enter_fault("handler returned an invalid request length");
                break;
            }
            iomem_request[0] = iomem_command;
            iomem_request_index = 1;
            if (iomem_request_size == 1) {
                iomem_dispatch_request();
            } else {
                iomem_begin_receive(IOMEM_STATE_REQUEST_COLLECT, TRUE);
            }
            break;

        case IOMEM_STATE_REQUEST_COLLECT:
            // Input bytes arrive through the common RX states below.
            break;

        case IOMEM_STATE_RESPONSE_NEXT:
            iomem_start_response();
            break;

        case IOMEM_STATE_RX_POLL_ENQUEUE:
            if (spi_controller_data_start(SPI_REGISTER_NONE, 0, &spi_id)) {
                iomem_state = IOMEM_STATE_RX_POLL_WAIT;
            }
            break;

        case IOMEM_STATE_RX_POLL_WAIT:
            if (spi_controller_check_complete(spi_id, &spi_response)) {
                if (spi_response.flags & IOMEM_RX_PENDING_BIT) {
                    iomem_state = IOMEM_STATE_RX_DATA_ENQUEUE;
                } else {
                    iomem_state = IOMEM_STATE_RX_POLL_ENQUEUE;
                }
            }
            break;

        case IOMEM_STATE_RX_DATA_ENQUEUE:
            if (spi_controller_data_start(SPI_REGISTER_APL2CTRL, 0, &spi_id)) {
                iomem_state = IOMEM_STATE_RX_DATA_WAIT;
            }
            break;

        case IOMEM_STATE_RX_DATA_WAIT:
            if (spi_controller_check_complete(spi_id, &spi_response)) {
                if (iomem_resume_state == IOMEM_STATE_COMMAND) {
                    iomem_command = spi_response.data;
                    iomem_active_command = iomem_find_command(iomem_command);
                    if (iomem_active_command == NULL) {
                        printf("Unknown IOMEM opcode 0x%02x\n", iomem_command);
                        iomem_begin_transmit(IOMEM_INVALID_COMMAND, IOMEM_STATE_IDLE);
                    } else {
                        uint8_t ack = IOMEM_COMMAND_ACK;
#ifdef IOMEM_CONTROLLER_TEST
                        if (iomem_test_ack_override) ack = iomem_test_ack_value;
#endif
                        iomem_begin_transmit(ack, IOMEM_STATE_REQUEST_START);
                    }
                } else if (iomem_resume_state == IOMEM_STATE_REQUEST_COLLECT) {
                    if (iomem_request_index >= iomem_request_size ||
                        iomem_request_index >= IOMEM_MAX_REQUEST) {
                        iomem_enter_fault("request index exceeded validated length");
                        break;
                    }
                    iomem_request[iomem_request_index++] = spi_response.data;
                    if (iomem_request_index == iomem_request_size) {
                        iomem_dispatch_request();
                    } else {
                        iomem_begin_receive(IOMEM_STATE_REQUEST_COLLECT, TRUE);
                    }
                } else {
                    iomem_enter_fault("received byte with no valid destination");
                }
            }
            break;

        case IOMEM_STATE_TX_DATA_ENQUEUE:
            if (spi_controller_data_start(SPI_REGISTER_CTRL2APL, iomem_data, &spi_id)) {
                iomem_state = IOMEM_STATE_TX_DATA_WAIT;
            }
            break;

        case IOMEM_STATE_TX_DATA_WAIT:
            if (spi_controller_check_complete(spi_id, &spi_response)) {
                iomem_state = IOMEM_STATE_TX_POLL_ENQUEUE;
            }
            break;

        case IOMEM_STATE_TX_POLL_ENQUEUE:
            if (spi_controller_data_start(SPI_REGISTER_NONE, 0, &spi_id)) {
                iomem_state = IOMEM_STATE_TX_POLL_WAIT;
            }
            break;

        case IOMEM_STATE_TX_POLL_WAIT:
            if (spi_controller_check_complete(spi_id, &spi_response)) {
                if (spi_response.flags & IOMEM_TX_PENDING_BIT) {
                    iomem_state = IOMEM_STATE_TX_POLL_ENQUEUE;
                } else {
                    iomem_timeout_enabled = FALSE;
                    iomem_state = iomem_resume_state;
                }
            }
            break;

        case IOMEM_STATE_FAULT:
        default:
            break;
    }

}

#ifdef IOMEM_CONTROLLER_TEST
uint32_t iomem_controller_test_timeout_remaining(void)
{
    return iomem_timeout_enabled ? iomem_watchdog : 0;
}

void iomem_controller_test_override_ack(uint8_t ack)
{
    iomem_test_ack_override = TRUE;
    iomem_test_ack_value = ack;
}

void iomem_controller_test_clear_ack_override(void)
{
    iomem_test_ack_override = FALSE;
    iomem_test_ack_value = IOMEM_COMMAND_ACK;
}

void iomem_controller_test_delay_next_response(uint32_t service_cycles)
{
    iomem_test_response_delay = service_cycles;
}
#endif
