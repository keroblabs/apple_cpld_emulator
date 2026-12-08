module mmu_addr(
    input           CLK_14M,
    input [15:0]    ADDR,
    input [2:0]     C073_BANK_DATA,
    input           MODE_SEL,
    input           BOOT_ACTIVE,

    input           EXP16_BANK,
    input           EXP16_WRITE,
    input           EXP16_RAM,

    input           SW_RAMRD,
    input           SW_RAMWR,
    input           SW_80STORE,
    input           SW_HIRES,
    input           SW_PAGE2,
    input           SW_ALTZP,

    input           SW_SLOTXROM,
    input           SW_SLOT3ROM,

    input           PHI_0,
    input           PH3,
    input           RESET,
    input           DMA_N,

    input           CPU_RW,

    output          RAM_EN_N,
    output          BUS_RD_N,
    output          BUS_WR_N,
    output          IOSEL_N,
    output          IOSTB_N,
    output          C0XX_N,

    // Physical address bits A18..A8. CPU A7..A0 connect directly to both
// SRAM; the emulator concatenates this field with ADDR[7:0].
    output [18:8]   MEM_ADDR_OUT
);

wire addr_12;
wire addr_16;
wire D_FXXX_INT;
wire DXXX_INT;
wire M_0XXX_BXXX_INT;
wire M_00_01XX_INT;
wire M_04_07FF_INT;  
wire M_2_3FFF_INT;  

wire IOSTB_INT_map;
wire IOSEL_INT_map;
wire C0XX_INT;
wire CFFF_INT;

wire[2:0] slot_index;
reg [2:0] aux_bank_select_r;

wire        ram_enabled;
wire        rom_enabled;
wire        internal_cxrom;
wire        read_phase_valid    = RESET & DMA_N & PH3;
wire        write_phase_valid   = RESET & DMA_N & PHI_0;
wire        access_phase_valid = RESET & DMA_N & (CPU_RW ? PH3 : PHI_0);
wire        exp16_ram_en        = CPU_RW ? EXP16_RAM : EXP16_WRITE;
wire        aux_bank_invalid    = (aux_bank_select_r == 3'd7) |
                                  ((aux_bank_select_r == 3'd6) & ~BOOT_ACTIVE);
wire [2:0]  aux_physical_bank   = aux_bank_invalid ? 3'd1 : (aux_bank_select_r + 3'd1);
wire [7:0]  ram_address_15_8    = {ADDR[15:13], addr_12, ADDR[11:8]};
wire [7:0]  slot_address_15_8   = IOSEL_INT_map ? {1'b0, slot_index, 4'b0000} : {1'b0, slot_index, ADDR[11:8]};

// $C073 is a write-only RamWorks-style bank register. Bits 7..3 do not
// participate. The physical bank is applied only to auxiliary memory.
wire        c073_write = C0XX_INT & (ADDR[7:0] == 8'h73) & ~CPU_RW;

always @(negedge PHI_0) begin
    if (~RESET) begin
        aux_bank_select_r <= 3'd0;
    end else if (DMA_N & c073_write) begin
        aux_bank_select_r <= C073_BANK_DATA;
    end
end

wire external_cx = access_phase_valid & ~MODE_SEL & ~internal_cxrom;
assign IOSTB_N      = ~(external_cx & IOSTB_INT_map);
assign IOSEL_N      = ~(external_cx & IOSEL_INT_map & (ADDR[10:8] != 3'd3));
// DMA denial suppresses core CPU C0xx accesses. Keep the decoder live during
// reset so TTL latches can take their reset value on the normal latch edge;
// stateful peripheral access pins apply RESET qualification at their inputs.
assign C0XX_N       = ~(C0XX_INT & DMA_N);

assign addr_12      = (DXXX_INT & exp16_ram_en) ? EXP16_BANK : ADDR[12];

// In integrated mode, the onboard image owns selected slot ROM reads;
// IOSTB is owned only while a slot is latched. Internal Apple Cx and system
// ROM reads are common to both modes.
wire integrated_slot_rom_read = MODE_SEL & CPU_RW & ~internal_cxrom &
                                (IOSEL_INT_map | (IOSTB_INT_map & (slot_index != 3'd0)));
wire logical_rom_read = rom_enabled | integrated_slot_rom_read;
wire [2:0] physical_ram_bank = logical_rom_read ? 3'd7 :
                               (ram_enabled & addr_16) ? aux_physical_bank : 3'd0;

// Bank 7 is ROM storage. Its physical WE is permitted only for a normal RAM
// write selected as AUX6 while bootstrap is active. Include the translated
// bank itself in the final guard so an erroneous translation cannot write it.
wire bank7_write_allowed = BOOT_ACTIVE & ram_enabled & addr_16 &
                           (aux_bank_select_r == 3'd6);
wire physical_bank7 = (physical_ram_bank == 3'd7);

// The single SRAM CE covers ordinary RAM and logical ROM reads. Read enable
// extends through PH3; SRAM writes remain strictly inside PHI_0/PHI2.
assign RAM_EN_N = ~(ram_enabled | logical_rom_read);
assign BUS_RD_N = ~(read_phase_valid & CPU_RW & (ram_enabled | logical_rom_read));
assign BUS_WR_N = ~(write_phase_valid & ~CPU_RW & ram_enabled &
                    (~physical_bank7 | bank7_write_allowed));

// Internal/system ROM uses CPU-relative offsets. Card IOSEL uses
// slot*0x1000 + A7..A0; IOSTB uses slot*0x1000 + A11..A0. An unselected
// address remains a don't-care and is never repaired by the emulator.
wire [7:0] physical_address_15_8 = logical_rom_read ?
                                   (rom_enabled ? ADDR[15:8] : slot_address_15_8) :
                                   ram_address_15_8;
assign MEM_ADDR_OUT = {physical_ram_bank, physical_address_15_8};

memory_map u_address_signals (
    .ADDR               (ADDR),
    .D_FXXX_INT         (D_FXXX_INT),
    .DXXX_INT           (DXXX_INT),
    .IOSTB_INT          (IOSTB_INT_map),
    .IOSEL_INT          (IOSEL_INT_map),
    .CFFF_INT           (CFFF_INT),
    .C0XX_INT           (C0XX_INT),

    .M_0XXX_BXXX_INT    (M_0XXX_BXXX_INT),
    .M_00_01XX_INT      (M_00_01XX_INT),  
    .M_04_07FF_INT      (M_04_07FF_INT),  
    .M_2_3FFF_INT       (M_2_3FFF_INT)        
);

mmu_addr16 u_mmu_addr16 (
    .PHI_0              (PHI_0),
    .RESET              (RESET),
    .CPU_RW             (CPU_RW),

    .M_0XXX_BXXX_INT    (M_0XXX_BXXX_INT),
    .M_00_01XX_INT      (M_00_01XX_INT),  
    .M_04_07FF_INT      (M_04_07FF_INT),  
    .M_2_3FFF_INT       (M_2_3FFF_INT),     
    .D_FXXX_INT         (D_FXXX_INT),
    .exp16_ram_en       (exp16_ram_en),

    .SW_RAMRD           (SW_RAMRD),
    .SW_RAMWR           (SW_RAMWR),
    .SW_80STORE         (SW_80STORE),
    .SW_HIRES           (SW_HIRES),
    .SW_PAGE2           (SW_PAGE2),
    .SW_ALTZP           (SW_ALTZP),

    .addr_16_out        (addr_16)
);

memory_select u_mmu_mem_select (
    .CLK_14M          (CLK_14M),
    .PHI_0            (PHI_0),
    .PH3              (PH3),
    .RESET            (RESET),
    .DMA_N            (DMA_N),
    .CPU_RW           (CPU_RW),
    .ADDR             (ADDR),

    .D_FXXX_INT       (D_FXXX_INT),
    .CFFF_INT         (CFFF_INT),
    .IOSTB_INT        (IOSTB_INT_map),
    .IOSEL_INT        (IOSEL_INT_map),
    .M_0XXX_BXXX_INT  (M_0XXX_BXXX_INT),

    .SW_SLOTXROM      (SW_SLOTXROM),
    .SW_SLOT3ROM      (SW_SLOT3ROM),
    .exp16_ram_en     (exp16_ram_en),

    .slot_index       (slot_index),
    .internal_cxrom   (internal_cxrom),
    .ram_enabled      (ram_enabled),
    .rom_enabled      (rom_enabled)
);

endmodule
