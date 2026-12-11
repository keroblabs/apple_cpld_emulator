#ifndef model_test_hpp
#define model_test_hpp

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////

#include "types.h"

////////////////////////////////////////////////////////////////////////////////////

#define REGISTER_SET(reg, fw, rtl)              if (fw->reg_##reg##_pending_set) {  rtl->reg_##reg##_pending_set = FALSE;               \
                                                                                    rtl->reg_##reg##_data = fw->reg_##reg##_data; }     \
                                                                            else {  rtl->reg_##reg##_pending_set = TRUE;          }

#define REGISTER_CLEAR(reg, fw, rtl)            if (fw->reg_##reg##_pending_clr) {  rtl->reg_##reg##_pending_clr = FALSE;               \
                                                                                    fw->reg_##reg##_data = rtl->reg_##reg##_data; }     \
                                                                            else {  rtl->reg_##reg##_pending_clr = TRUE;          }

#define REGISTER_SET_DONE(reg, fw, rtl)         fw->reg_##reg##_pending_state = rtl->reg_##reg##_pending_state
#define REGISTER_CLEAR_DONE(reg, fw, rtl)       fw->reg_##reg##_pending_state = rtl->reg_##reg##_pending_state

#define REGISTER_DEFINE(reg)                    bool_t  reg_##reg##_pending_set;     \
                                                bool_t  reg_##reg##_pending_clr;     \
                                                bool_t  reg_##reg##_pending_state;   \
                                                uint8_t reg_##reg##_data

////////////////////////////////////////////////////////////////////////////////////


typedef struct cpld_model_MMU_t_
{
    bool_t DEVSEL_N;
    bool_t IOSEL_N;
    bool_t IOSTB_N;
    bool_t C0XX_N;

    bool_t          EXP16_BANK;
    bool_t          EXP16_RAM;
    bool_t          EXP16_WRITE;

    bool_t          SW_RAMRD;
    bool_t          SW_RAMWR;
    bool_t          SW_SLOTXROM;
    bool_t          SW_SLOT3ROM;
    bool_t          SW_ALTZP;
    bool_t          SW_80STORE;

    bool_t          SW_PAGE2;
    bool_t          SW_HIRES;
    
    bool_t ram_en_n;
    bool_t bus_rd_n;
    bool_t bus_wr_n;
    bool_t reset_n;
    bool_t dma_n;
    bool_t phi_0;
    bool_t phi_3;
    bool_t phi2_o;
    bool_t cpu_bus_valid;
    bool_t resolved_data_valid;
    bool_t cpu_driver_valid;
    bool_t cpu_write_publish_pending;
    bool_t cpu_write_data_valid;
    bool_t cpu_write_cycle_valid;
    bool_t cpu_write_terminated;
    bool_t cpu_write_sram_committed;
    bool_t cpu_write_phase_started;
    bool_t cpu_write_phase_contention;
    bool_t cpu_write_phase_pin_invalid;
    bool_t cpld_driver_valid;
    bool_t ram_driver_valid;
    bool_t external_driver_valid;
    uint8_t cpu_driver_data;
    uint8_t cpu_write_data;
    uint8_t cpld_driver_data;
    uint8_t cpld_driver_enable;
    uint8_t ram_driver_data;
    uint8_t external_driver_data;
    unsigned external_driver_owner;

    uint32_t cpu_address; // original 16-bit address from the CPU
    uint32_t mem_address; // physical MMU address after translation
    uint32_t cpu_write_address;
    uint32_t cpu_write_mem_address;
    uint32_t cpu_write_phase_mem_address;
    uint8_t  bus_state;
    bool_t   cpu_rw;
    uint8_t  data_in;
    uint8_t  data_out;
    uint8_t  bus_xfer_phase;

    // Write completion uses the pins captured while PHI2_O still makes them
    // valid; these stored selects are consumed after the later read/completion
    // sample because write-side selects have already deasserted by then.
    bool_t cpu_write_devsel_n;
    bool_t cpu_write_iosel_n;
    bool_t cpu_write_iostb_n;
    bool_t cpu_write_c0bx_n;
    bool_t cpu_write_ram_en_n;
    bool_t cpu_write_bus_rd_n;
    bool_t cpu_write_bus_wr_n;
    bool_t cpu_write_data_en_n;

    // Half-master-edge timestamps make the prescribed +T publication and
    // +T/2 completion boundaries directly observable in directed tests.
    uint64_t master_half_edge_counter;
    uint64_t last_phi2_rise_edge;
    uint64_t last_write_publish_edge;
    uint64_t last_phi2_fall_edge;
    uint64_t last_bus_sample_edge;
    uint64_t last_data_capture_edge;
    uint64_t last_sram_write_commit_edge;
    uint64_t sram_write_commit_count;
    uint64_t cpu_write_sram_commit_count_before;

    uint64_t clock_counter;
    uint64_t oscillator_cycle_counter;

} cpld_model_MMU_t;

typedef struct cpld_model_IOU_t_
{
    bool_t C0XX_N;

    uint8_t data_bus;
    bool_t data_en_n;
    uint16_t address_in;

    bool_t spk;
    bool_t prev_spk;

    bool_t casout;

    //bool_t pdl_strobe;
    //bool_t pdl_strobe_prev;

    bool_t c0bx_n;

    bool_t   spi_pending;
    uint16_t spi_data_send;
    uint16_t spi_data_rcvr;
    uint8_t  spi_bit_index;
    uint8_t  spi_slave_state;
    uint8_t  spi_clock_div;
    uint8_t  spi_half_fraction;
    uint8_t  spi_half_period;
    uint8_t  spi_init_clocks;
    uint8_t  spi_miso_latched;
    uint8_t  spi_id;
    uint64_t spi_frame_counter;

    //uint64_t cycles_pdl_0;
    //uint64_t cycles_pdl_1;
    //uint64_t cycles_pdl_2;
    //uint64_t cycles_pdl_3;


} cpld_model_IOU_t;

typedef enum
{
    CPLD_MODE_DESKTOP = 0,
    CPLD_MODE_INTEGRATED = 1
} cpld_mode_t;

typedef struct cpld_data_t_
{
    cpld_mode_t      mode;
    cpld_model_MMU_t MMU;
    cpld_model_IOU_t IOU;

} cpld_data_t;

////////////////////////////////////////////////////////////////////////////////////

// Shared with the C-side SPI request/response queue.
typedef enum
{
    SPI_SLAVE_STATE_IDLE = 0,
    SPI_SLAVE_STATE_RESET_LOW,
    SPI_SLAVE_STATE_RESET_HIGH,
    SPI_SLAVE_STATE_SHIFT_LOW,
    SPI_SLAVE_STATE_SHIFT_HIGH,
    SPI_SLAVE_STATE_WAIT_LOW,
    SPI_SLAVE_STATE_WAIT_HIGH,
    SPI_SLAVE_STATE_CLOSE,
    SPI_SLAVE_STATE_DONE
} spi_slave_state_t;

void rtl_model_init( void );

// Board startup selects the strap before the first reset clock edge.
void rtl_model_reset( cpld_data_t *cpld_data, cpld_mode_t mode );
// Complete one CPU bus request. Returns TRUE only after a completed cycle
// with reset inactive and CPU bus ownership granted by raw RESET/DMA_N pins.
bool_t rtl_model_iterate( uint32_t address, bool_t cpu_rw, uint8_t data_in,
                          cpld_model_MMU_t * cpld_model_MMU,
                          cpld_model_IOU_t * cpld_model_IOU );

// Advance exactly one CLK_14M transition through the central evaluation
// scheduler. Directed timing checks use this to inspect both half edges.
bool_t rtl_model_step_master_edge( cpld_model_MMU_t *mmu,
                                   cpld_model_IOU_t *iou );

////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* sdram_ctrl_test_hpp */
