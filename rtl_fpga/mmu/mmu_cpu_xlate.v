// -----------------------------------------------------------------------------
// mmu_cpu_xlate
//
// CPU logical-address -> physical-address translator (pre-shuffle).
// Implements the banking matrix in apple2_memory_design.md §7:
//   - Apple IIe banking for bank $00 (RAMRD/RAMWRT/80STORE/PAGE2/HIRES/ALTZP).
//   - Cx/C3 ROM routing (INTCXROM, INTC3ROM) and slot ROM map (§16).
//   - Apple IIe system ROM in bank $FF (§17).
//   - Language Card (LCRAM/LCBNK2/LCWRT) in $D000-$FFFF.
//   - IIGS flat banks $02..$EF (pass-through).
//   - BOOTROM overlay on banks $F0..$FF (§7.6).
//   - BANK_SEL (8-bit) aux-bank remap on bank $01 (§7.7).
//
// SHADOW bit 6 (I/O remap to bank $E0) is deliberately NOT implemented
// (§7.9): cs_C0XX is unconditionally cpu_addr[23:8] == 16'h00C0.
//
// All outputs are combinational, except active_slot[2:0] which is the
// $C800-$CFFF tracking register described in §16.3.
// -----------------------------------------------------------------------------
module mmu_cpu_xlate (
    input  wire        clk,
    input  wire        reset_n,

    // CPU bus
    input  wire [23:0] cpu_addr,
    input  wire        cpu_rw,        // 1=read, 0=write
    input  wire        cpu_access,    // qualifier: this clk is the CPU slot edge

    // Soft switches
    input  wire        SW_80STORE,
    input  wire        SW_RAMRD,
    input  wire        SW_RAMWRT,
    input  wire        SW_INTCXROM,
    input  wire        SW_ALTZP,
    input  wire        SW_INTC3ROM,
    input  wire        SW_PAGE2,
    input  wire        SW_HIRES,
    input  wire        SW_BOOTROM,
    input  wire        SW_ROMWRT,
    input  wire        SW_LCRAM,
    input  wire        SW_LCBNK2,
    input  wire        SW_LCWRT,
    input  wire [7:0]  SW_BANK_SEL,

    // Outputs
    output wire [23:0] cpu_phys_addr, // 24-bit physical (pre-shuffle)
    output wire        aux_sel,       // diagnostic: 1 = AUX bank selected
    output wire        cs_rom,        // ROM overlay / system ROM / slot ROM target
    output wire        cs_C0XX,       // $00_C0xx I/O page
    output wire        write_inhibit  // write blocked (ROM region without ROMWRT, LC write disabled, etc.)
);

    // ---- address-range decode ---------------------------------------------------
    wire addr_bank0    = (cpu_addr[23:16] == 8'h00);
    wire addr_bank1    = (cpu_addr[23:16] == 8'h01);
    wire addr_zp_stk   = addr_bank0 && (cpu_addr[15:9]  == 7'b0000000);
    wire addr_text1    = addr_bank0 && (cpu_addr[15:10] == 6'b000001);
    wire addr_hires1   = addr_bank0 && (cpu_addr[15:13] == 3'b001);
    wire addr_lc       = addr_bank0 && (cpu_addr[15:12] >= 4'hD);
    wire addr_lc_d000  = addr_bank0 && (cpu_addr[15:12] == 4'hD);

    assign cs_C0XX     = (cpu_addr[23:8] == 16'h00C0);

    // $C100-$CFFF region (peripheral / system ROM window)
    wire addr_cxxx     = addr_bank0 && (cpu_addr[15:12] == 4'hC)
                                    && (cpu_addr[11:8]  != 4'h0);
    wire addr_slot_sel = addr_cxxx && (cpu_addr[11:8] >= 4'h1)
                                   && (cpu_addr[11:8] <= 4'h7); // $Cs00-$CsFF
    wire addr_c8xx     = addr_cxxx && (cpu_addr[11] == 1'b1);   // $C800-$CFFF
    wire addr_cfff     = addr_bank0 && (cpu_addr[15:0] == 16'hCFFF);

    wire [2:0] slot_num = cpu_addr[10:8];
    wire       is_slot3 = (slot_num == 3'd3);

    // ---- IIe banking decision (bank $00) ---------------------------------------
    // §7.1, §7.2
    wire hires_store_override = SW_80STORE && SW_HIRES;
    wire aux_read =
        addr_text1                       ? (SW_80STORE ? SW_PAGE2 : SW_RAMRD)  :
        (addr_hires1 && hires_store_override) ? SW_PAGE2                       :
        addr_hires1                      ? SW_RAMRD                            :
        addr_zp_stk                      ? SW_ALTZP                            :
        addr_lc                          ? SW_ALTZP                            :
                                           SW_RAMRD;
    wire aux_write =
        addr_text1                       ? (SW_80STORE ? SW_PAGE2 : SW_RAMWRT) :
        (addr_hires1 && hires_store_override) ? SW_PAGE2                       :
        addr_hires1                      ? SW_RAMWRT                           :
        addr_zp_stk                      ? SW_ALTZP                            :
        addr_lc                          ? SW_ALTZP                            :
                                           SW_RAMWRT;

    wire aux_active = cpu_rw ? aux_read : aux_write;
    assign aux_sel  = aux_active;

    // ---- ROM routing (Cx, C3, LC-ROM, BOOTROM) ---------------------------------
    // §7.3, §7.4, §7.6, §16, §17
    wire intc3_active = is_slot3 && SW_INTC3ROM && !SW_INTCXROM;

    // Slot ROM (bank $F0) selection
    wire slot_rom_iosel = addr_slot_sel && !SW_INTCXROM && !intc3_active;
    wire slot_rom_iostb = addr_c8xx     && !SW_INTCXROM && active_slot_valid && !addr_cfff;

    // Internal system ROM (bank $FF) selection
    wire introm_cxxx    = addr_slot_sel && SW_INTCXROM;
    wire introm_c8xx    = addr_c8xx     && SW_INTCXROM;
    wire introm_c3      = intc3_active;

    // LC read-from-ROM
    wire lc_rom_active  = addr_lc && !SW_LCRAM;

    wire any_system_rom = introm_cxxx | introm_c8xx | introm_c3 | lc_rom_active;
    wire any_slot_rom   = slot_rom_iosel | slot_rom_iostb;

    // BOOTROM overlay on banks $F0..$FF (§7.6)
    wire in_F_banks     = (cpu_addr[23:20] == 4'hF);
    wire bootrom_overlay = SW_BOOTROM && in_F_banks;

    assign cs_rom = any_system_rom | any_slot_rom | bootrom_overlay;

    // ---- IOSTB / active_slot tracking (§16.3) ----------------------------------
    reg  [2:0] active_slot;
    reg        active_slot_v;
    wire       active_slot_valid = active_slot_v;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            active_slot   <= 3'd0;
            active_slot_v <= 1'b0;
        end else if (cpu_access) begin
            if (addr_cfff) begin
                // CLRROM strobe clears active slot
                active_slot_v <= 1'b0;
            end else if (addr_slot_sel && !SW_INTCXROM && !intc3_active) begin
                active_slot   <= slot_num;
                active_slot_v <= 1'b1;
            end
        end
    end

    // ---- ROM physical-address synthesis ----------------------------------------
    reg [23:0] rom_phys;
    always @(*) begin
        rom_phys = 24'hFF0000; // default: system ROM base
        if (slot_rom_iosel) begin
            // $F0_s000 + s*$1000 (IOSEL) — first 256 bytes carry the slot image
            // §16.2 formula
            rom_phys = {8'hF0, 1'b0, slot_num, 4'h0, cpu_addr[7:0]};
        end else if (slot_rom_iostb) begin
            // $F0_s800 + offset (IOSTB)
            rom_phys = {8'hF0, 1'b0, active_slot, 1'b1, cpu_addr[10:0]};
        end else if (introm_cxxx | introm_c8xx | introm_c3) begin
            rom_phys = {8'hFF, cpu_addr[15:0]};
        end else if (lc_rom_active) begin
            rom_phys = {8'hFF, cpu_addr[15:0]};
        end else if (bootrom_overlay) begin
            // Pass-through; BRAM aliases via low 12 bits at the top wrapper.
            rom_phys = cpu_addr;
        end
    end

    // ---- LC RAM physical address (§7.4) ----------------------------------------
    // Bank-2 $D000 image is stored at physical $C000-$CFFF of LC RAM.
    wire        lc_ram_path  = addr_lc && SW_LCRAM;
    wire        lc_bank1_d0  = addr_lc_d000 && !SW_LCBNK2; // bank 1 image at $D000
    wire [3:0]  lc_nibble    = (addr_lc_d000 && SW_LCBNK2) ? 4'hC : cpu_addr[15:12];
    wire [15:0] lc_offset    = {lc_nibble, cpu_addr[11:0]};
    // unused-warning silencer
    wire        _unused_lc_b1 = lc_bank1_d0;

    // ---- BANK_SEL remap on bank $01 (§7.7) -------------------------------------
    // SW_BANK_SEL == 0  -> stay in native bank $01 (shuffle applies)
    // SW_BANK_SEL = N>0 -> physical bank = N+1 ($02..$FF)
    wire [7:0] bank_sel_remap = SW_BANK_SEL + 8'd1;
    wire       bank_sel_active = addr_bank1 && (SW_BANK_SEL != 8'h00);

    // ---- Final physical-address mux --------------------------------------------
    reg [23:0] phys;
    always @(*) begin
        if (cs_rom) begin
            phys = rom_phys;
        end else if (addr_bank0 && !cs_C0XX) begin
            // Bank $00/$01 IIe RAM image.  AUX selection folds into A16.
            phys = {7'd0, aux_active, cpu_addr[15:0]};
            if (lc_ram_path) begin
                phys = {7'd0, aux_active, lc_offset};
            end
        end else if (bank_sel_active) begin
            phys = {bank_sel_remap, cpu_addr[15:0]};
        end else begin
            phys = cpu_addr;
        end
    end

    assign cpu_phys_addr = phys;

    // ---- Write inhibit (§7.3 ROMWRT, §7.4 LC, §7.6 BOOTROM) --------------------
    wire write_to_rom_region =
        any_system_rom | any_slot_rom | bootrom_overlay;
    wire lc_write_block = addr_lc && !SW_LCWRT && SW_LCRAM;

    assign write_inhibit =
        (write_to_rom_region && !SW_ROMWRT) |
        lc_write_block |
        cs_C0XX;

endmodule
