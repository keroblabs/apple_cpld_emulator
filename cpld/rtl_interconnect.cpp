#include "rtl_interface.h"

// The combined Verilog top already connects IOU switches into the MMU.
// Only project the externally visible signals into the emulator's bus state.
void rtl_interconnect_capture( cpld_model_t *context )
{
    cpld_model_MMU_t *mmu = context->mmu;
    cpld_model_IOU_t *iou = context->iou;
    rtl_model_t *rtl = context->p_model;

    // The CPLD supplies physical A18..A8. CPU A7..A0 are hardwired to both
    // memories; software only concatenates those directly connected pins.
    mmu->mem_address = ( static_cast<uint32_t>( rtl->MEM_ADDR_OUT ) << 8 ) |
                       ( mmu->cpu_address & 0xFFu );

    mmu->IOSEL_N = rtl->IOSEL_N;
    mmu->IOSTB_N = rtl->IOSTB_N;
    mmu->DEVSEL_N = rtl->DEVSEL_N;
    mmu->ram_en_n = rtl->RAM_EN_N;
    mmu->bus_rd_n = rtl->BUS_RD_N;
    mmu->bus_wr_n = rtl->BUS_WR_N;
    mmu->reset_n = rtl->RESET;
    mmu->dma_n = rtl->DMA_N;
    mmu->phi_0 = rtl_model_observe_phi0( rtl );
    mmu->phi_3 = rtl_model_observe_ph3( rtl );
    mmu->phi2_o = rtl->PHI2_O;
    // Keep the physical split-inout ownership current at every master edge.
    // Write termination is validated before the SRAM model commits, so it
    // cannot rely on the later post-PHI2 CPU sample to discover contention.
    mmu->cpld_driver_enable = static_cast<uint8_t>( rtl->DATA__en );
    mmu->cpld_driver_valid = mmu->cpld_driver_enable != 0;
    iou->data_en_n = rtl->DATA_EN_N;
    iou->c0bx_n = rtl->C0BX_N;
    iou->spk = rtl->SPK_OUT;
    iou->casout = rtl->CAS_OUT;
}
