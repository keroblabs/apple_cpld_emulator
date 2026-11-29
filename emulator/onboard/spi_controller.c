#include "spi_controller.h"

#include "rtl_model.h"
#include "t_threads.h"

#include <string.h>

//////////////////////////////////////////////////////////////////////////////////////

#define SPI_QUEUE_RECORDS       8u
#define SPI_QUEUE_CAPACITY      (SPI_QUEUE_RECORDS - 1u)

typedef struct spi_queue_t_
{
    spi_data_t records[SPI_QUEUE_RECORDS];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} spi_queue_t;

static spi_queue_t spi_queue_tx;
static spi_queue_t spi_queue_rx;
static bool_t spi_id_in_use[256];
static uint8_t spi_id_counter;
static uint8_t spi_outstanding_count;
static void *spi_queue_mutex;

static void spi_queue_lock(void)
{
    if (spi_queue_mutex != NULL) tthread_mutex_lock(spi_queue_mutex);
}

static void spi_queue_unlock(void)
{
    if (spi_queue_mutex != NULL) tthread_mutex_unlock(spi_queue_mutex);
}

static bool_t spi_queue_push(spi_queue_t *queue, const spi_data_t *record)
{
    if (queue->count >= SPI_QUEUE_CAPACITY) return FALSE;
    queue->records[queue->tail] = *record;
    queue->tail = (uint8_t)((queue->tail + 1u) % SPI_QUEUE_RECORDS);
    queue->count++;
    return TRUE;
}

static bool_t spi_queue_pop(spi_queue_t *queue, spi_data_t *record)
{
    if (queue->count == 0) return FALSE;
    *record = queue->records[queue->head];
    queue->head = (uint8_t)((queue->head + 1u) % SPI_QUEUE_RECORDS);
    queue->count--;
    return TRUE;
}

void spi_controller_init(void)
{
    memset(&spi_queue_tx, 0, sizeof(spi_queue_tx));
    memset(&spi_queue_rx, 0, sizeof(spi_queue_rx));
    memset(spi_id_in_use, 0, sizeof(spi_id_in_use));
    spi_id_counter = 0;
    spi_outstanding_count = 0;
    if (spi_queue_mutex == NULL) spi_queue_mutex = tthread_mutex_init();
}

bool_t spi_controller_data_start(uint8_t addr, uint8_t data_in, uint8_t *id)
{
    spi_data_t request;
    uint16_t attempts;

    if (id == NULL) return FALSE;

    spi_queue_lock();
    if (spi_outstanding_count >= SPI_QUEUE_CAPACITY ||
        spi_queue_tx.count >= SPI_QUEUE_CAPACITY) {
        spi_queue_unlock();
        return FALSE;
    }

    for (attempts = 0; attempts < 256u; ++attempts) {
        const uint8_t candidate = spi_id_counter++;
        if (!spi_id_in_use[candidate]) {
            request.id = candidate;
            spi_id_in_use[candidate] = TRUE;
            break;
        }
    }
    if (attempts == 256u) {
        spi_queue_unlock();
        return FALSE;
    }

    request.addr = addr;
    request.data = data_in;
    request.flags = 0;
    if (!spi_queue_push(&spi_queue_tx, &request)) {
        spi_id_in_use[request.id] = FALSE;
        spi_queue_unlock();
        return FALSE;
    }

    spi_outstanding_count++;
    *id = request.id;
    spi_queue_unlock();
    return TRUE;
}

bool_t spi_controller_check_complete(uint8_t id, spi_data_t *spi_resp)
{
    uint8_t offset;

    if (spi_resp == NULL) return FALSE;

    spi_queue_lock();
    for (offset = 0; offset < spi_queue_rx.count; ++offset) {
        const uint8_t index = (uint8_t)((spi_queue_rx.head + offset) % SPI_QUEUE_RECORDS);
        if (spi_queue_rx.records[index].id == id) {
            uint8_t shift;
            *spi_resp = spi_queue_rx.records[index];
            for (shift = offset; shift + 1u < spi_queue_rx.count; ++shift) {
                const uint8_t to = (uint8_t)((spi_queue_rx.head + shift) % SPI_QUEUE_RECORDS);
                const uint8_t from = (uint8_t)((spi_queue_rx.head + shift + 1u) % SPI_QUEUE_RECORDS);
                spi_queue_rx.records[to] = spi_queue_rx.records[from];
            }
            spi_queue_rx.tail = (uint8_t)((spi_queue_rx.tail + SPI_QUEUE_RECORDS - 1u) % SPI_QUEUE_RECORDS);
            spi_queue_rx.count--;
            spi_id_in_use[id] = FALSE;
            if (spi_outstanding_count > 0) spi_outstanding_count--;
            spi_queue_unlock();
            return TRUE;
        }
    }
    spi_queue_unlock();
    return FALSE;
}

void spi_controller_process(void *p_cpld)
{
    cpld_data_t *cpld = (cpld_data_t *)p_cpld;

    if (cpld->IOU.spi_slave_state == SPI_SLAVE_STATE_DONE) {
        spi_data_t response;
        response.id = cpld->IOU.spi_id;
        response.flags = (cpld->IOU.spi_data_rcvr >> 8) & 0x1Fu;
        response.data = cpld->IOU.spi_data_rcvr & 0xFFu;
        response.addr = 0;

        spi_queue_lock();
        if (!spi_queue_push(&spi_queue_rx, &response)) {
            // Keep DONE asserted until the reserved response slot is available.
            spi_queue_unlock();
            return;
        }
        cpld->IOU.spi_pending = FALSE;
        cpld->IOU.spi_slave_state = SPI_SLAVE_STATE_IDLE;
        spi_queue_unlock();
        return;
    }

    if (!cpld->IOU.spi_pending && cpld->IOU.spi_slave_state == SPI_SLAVE_STATE_IDLE) {
        spi_data_t request;
        bool_t have_request;

        spi_queue_lock();
        have_request = spi_queue_pop(&spi_queue_tx, &request);
        spi_queue_unlock();

        if (have_request) {
            cpld->IOU.spi_id = request.id;
            cpld->IOU.spi_data_send = ((uint16_t)request.addr << 8) | request.data;
            cpld->IOU.spi_pending = TRUE;
        }
    }
}
