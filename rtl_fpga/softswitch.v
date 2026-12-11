// -----------------------------------------------------------------------------
// softswitch — Apple IIe / IIGS soft-switch register file
//
// Decodes and manages every soft-switch register defined in
// docs/docs_design/softswitch_design.md.
//
// Decoded regions (all qualified by mem_dev_io from the MMU):
//   $C000-$C00F  Auxiliary memory switches (80STORE, RAMRD, RAMWRT, ALTZP,
//                INTCXROM, INTC3ROM, 80COL, ALTCHARSET) — strobe.
//   $C010-$C01F  Status reads (bit 7 reflects current switch state).
//                $C019 returns ~v_blanking. $C010 (KBDSTRB) is handled by
//                onboard_io, not here.
//   $C021        MONOCOLOR     (write-register, bit 7).
//   $C022        TBCOLOR       (full byte: [7:4]=fg, [3:0]=bg).
//   $C029        NEWVIDEO      (full byte; SHR_EN=[7], SHR_MONO=[5]).
//   $C035        SHADOW        (bits [6:0]; bit 7 read-as-0).
//   $C036        CYAREG        (bit 7 = CPU speed).
//   $C04E        ROMWRT        (bit 7 = enable writes to ROM region).
//   $C04F        BOOTROM       (bit 7 = bootloader overlay).
//   $C050-$C05F  Video mode strobes (TEXT, MIXED, PAGE2, HIRES,
//                AN0-AN2, DHIRES/AN3).
//   $C068        STATEREG      (packed read-only composite).
//   $C073        BANK_SEL      (4-bit aux bank, RamWorks-style).
//   $C080-$C08F  Language Card (two-access write-enable arming + bank
//                select).
//
// $C000 write strobes CLR80COL; $C000 read is owned by onboard_io
// (keyboard data). The keyboard module clears the strobe on read of
// $C010; this module decodes $C010-$C01F status reads via the address
// mux but does not act on $C010 writes.
//
// References:
//   docs/docs_design/softswitch_design.md
//   docs/docs_architecture/soft-switches-reformatted.md
// -----------------------------------------------------------------------------
module softswitch (
    input  wire        clk,             // System clock
    input  wire        reset_n,         // Active-low reset

    // CPU Bus Interface
    input  wire [7:0]  cpu_addr,        // Low 8 bits of CPU address ($C0xx)
    input  wire [7:0]  cpu_din,
    output reg  [7:0]  cpu_dout,
    input  wire        cpu_rw,          // 1 = read, 0 = write
    input  wire        cpu_phi,         // one-cycle pulse per CPU bus cycle

    // MMU Qualifier
    input  wire        mem_dev_io,      // I/O page access ($C000-$C0FF) from MMU

    // External Input
    input  wire        v_blanking,      // active-high during VBL

    // Bus Select
    output wire        softsw_bus_cs,   // soft-switch owns the read bus this cycle

    // Memory-banking outputs
    output wire        SW_80STORE,
    output wire        SW_RAMRD,
    output wire        SW_RAMWRT,
    output wire        SW_INTCXROM,
    output wire        SW_ALTZP,
    output wire        SW_INTC3ROM,

    // Video-mode outputs
    output wire        SW_80COL,
    output wire        SW_ALTCHARSET,
    output wire        SW_TEXT,
    output wire        SW_MIXED,
    output wire        SW_PAGE2,
    output wire        SW_HIRES,
    output wire        SW_AN0,
    output wire        SW_AN1,
    output wire        SW_AN2,
    output wire        SW_DHIRES,

    // IIGS video extensions
    output wire        SW_SHR_EN,       // NEWVIDEO bit 7
    output wire        SW_SHR_MONO,     // NEWVIDEO bit 5
    output wire        SW_MONOCOLOR,    // $C021 bit 7
    output wire [7:0]  SW_TBCOLOR,      // $C022

    // System control
    output wire        SW_BOOTROM,
    output wire        SW_ROMWRT,
    output wire        SW_CPU_SPEED,

    // Extended bank select
    output wire [3:0]  SW_BANK_SEL,

    // Language Card
    output wire        SW_LCRAM,
    output wire        SW_LCBNK2,
    output wire        SW_LCWRT,
    output wire        SW_LC_PREWRITE,

    // Shadow
    output wire [6:0]  SW_SHADOW
);

//////////////////////////////////////////////////////////////////////////////////////
// Soft-Switch Registers
//////////////////////////////////////////////////////////////////////////////////////

// Auxiliary memory switches ($C000-$C00F)
reg ss_80store;
reg ss_ramrd;
reg ss_ramwrt;
reg ss_intcxrom;
reg ss_altzp;
reg ss_intc3rom;
reg ss_80col;
reg ss_altcharset;

// Video mode switches ($C050-$C05F)
reg ss_text;
reg ss_mixed;
reg ss_page2;
reg ss_hires;
reg ss_an0;
reg ss_an1;
reg ss_an2;
reg ss_dhires;

// IIGS video registers
reg       ss_monocolor;   // $C021 bit 7
reg [7:0] ss_tbcolor;     // $C022
reg [7:0] ss_newvideo;    // $C029

// Extended bank select ($C073)
reg [3:0] ss_bank_sel;

// Language card state ($C080-$C08F)
reg ss_lcram;
reg ss_lcbnk2;
reg ss_lcwrt;
reg ss_lc_prewrite;

// Bootloader state ($C04E-$C04F)
reg ss_bootrom;
reg ss_romwrt;

// SHADOW register ($C035)
reg [6:0] ss_shadow;

// CYAREG state ($C036)
reg ss_cpu_speed;

//////////////////////////////////////////////////////////////////////////////////////
// Output Assignments
//////////////////////////////////////////////////////////////////////////////////////

assign SW_80STORE    = ss_80store;
assign SW_RAMRD      = ss_ramrd;
assign SW_RAMWRT     = ss_ramwrt;
assign SW_INTCXROM   = ss_intcxrom;
assign SW_ALTZP      = ss_altzp;
assign SW_INTC3ROM   = ss_intc3rom;
assign SW_80COL      = ss_80col;
assign SW_ALTCHARSET = ss_altcharset;

assign SW_TEXT       = ss_text;
assign SW_MIXED      = ss_mixed;
assign SW_PAGE2      = ss_page2;
assign SW_HIRES      = ss_hires;
assign SW_AN0        = ss_an0;
assign SW_AN1        = ss_an1;
assign SW_AN2        = ss_an2;
assign SW_DHIRES     = ss_dhires;

assign SW_SHR_EN     = ss_newvideo[7];
assign SW_SHR_MONO   = ss_newvideo[5];
assign SW_MONOCOLOR  = ss_monocolor;
assign SW_TBCOLOR    = ss_tbcolor;

assign SW_BOOTROM    = ss_bootrom;
assign SW_ROMWRT     = ss_romwrt;
assign SW_CPU_SPEED  = ss_cpu_speed;

assign SW_BANK_SEL   = ss_bank_sel;

assign SW_LCRAM      = ss_lcram;
assign SW_LCBNK2     = ss_lcbnk2;
assign SW_LCWRT      = ss_lcwrt;
assign SW_LC_PREWRITE = ss_lc_prewrite;

assign SW_SHADOW     = ss_shadow;

//////////////////////////////////////////////////////////////////////////////////////
// Address Decode (qualified by mem_dev_io)
//////////////////////////////////////////////////////////////////////////////////////

wire [3:0] ss_idx = cpu_addr[3:0];

wire addr_ss_aux       = mem_dev_io && (cpu_addr[7:4] == 4'h0);    // $C000-$C00F
wire addr_ss_status    = mem_dev_io && (cpu_addr[7:4] == 4'h1);    // $C010-$C01F
wire addr_ss_monocolor = mem_dev_io && (cpu_addr[7:0] == 8'h21);   // $C021
wire addr_ss_tbcolor   = mem_dev_io && (cpu_addr[7:0] == 8'h22);   // $C022
wire addr_ss_newvideo  = mem_dev_io && (cpu_addr[7:0] == 8'h29);   // $C029
wire addr_ss_shadow    = mem_dev_io && (cpu_addr[7:0] == 8'h35);   // $C035
wire addr_ss_cyareg    = mem_dev_io && (cpu_addr[7:0] == 8'h36);   // $C036
wire addr_ss_romwrt    = mem_dev_io && (cpu_addr[7:0] == 8'h4E);   // $C04E
wire addr_ss_bootrom   = mem_dev_io && (cpu_addr[7:0] == 8'h4F);   // $C04F
wire addr_ss_vid       = mem_dev_io && (cpu_addr[7:4] == 4'h5);    // $C050-$C05F
wire addr_ss_state     = mem_dev_io && (cpu_addr[7:0] == 8'h68);   // $C068
wire addr_ss_bank      = mem_dev_io && (cpu_addr[7:0] == 8'h73);   // $C073
wire addr_ss_lc        = mem_dev_io && (cpu_addr[7:4] == 4'h8);    // $C080-$C08F

//////////////////////////////////////////////////////////////////////////////////////
// Bus Select
//
// NOTE: addr_ss_aux is decoded across $C000-$C00F. The CPU read mux below
// only drives data for the strobe + status range it actually owns; reads
// to $C000 must be served by onboard_io (keyboard). We therefore exclude
// the read-path overlap for addr_ss_aux at the $C000 byte by *not*
// asserting softsw_bus_cs for read accesses to $C000 (kbd_data overlap).
// Writes to $C000 still strobe CLR80COL.
//////////////////////////////////////////////////////////////////////////////////////

wire addr_ss_aux_no_kbd_read = addr_ss_aux &&
                               !(cpu_rw && (cpu_addr[7:0] == 8'h00));

assign softsw_bus_cs = addr_ss_aux_no_kbd_read
                    || addr_ss_status
                    || addr_ss_monocolor || addr_ss_tbcolor
                    || addr_ss_newvideo
                    || addr_ss_shadow    || addr_ss_cyareg
                    || addr_ss_romwrt    || addr_ss_bootrom
                    || addr_ss_vid       || addr_ss_state
                    || addr_ss_bank      || addr_ss_lc;

//////////////////////////////////////////////////////////////////////////////////////
// CPU Read Data Mux
//////////////////////////////////////////////////////////////////////////////////////

always @(*) begin
    cpu_dout = 8'h00;

    if (mem_dev_io && cpu_rw) begin
        case (cpu_addr[7:0])
            // Status reads ($C010-$C01F).
            // $C010 (KBDSTRB) is owned by onboard_io — we leave the mux at 0
            // here; the bus arbiter will not select softswitch for $C010.
            8'h11: cpu_dout = {ss_lcbnk2,     7'b0};
            8'h12: cpu_dout = {ss_lcram,      7'b0};
            8'h13: cpu_dout = {ss_ramrd,      7'b0};
            8'h14: cpu_dout = {ss_ramwrt,     7'b0};
            8'h15: cpu_dout = {ss_intcxrom,   7'b0};
            8'h16: cpu_dout = {ss_altzp,      7'b0};
            8'h17: cpu_dout = {ss_intc3rom,   7'b0};
            8'h18: cpu_dout = {ss_80store,    7'b0};
            8'h19: cpu_dout = {~v_blanking,   7'b0};
            8'h1A: cpu_dout = {ss_text,       7'b0};
            8'h1B: cpu_dout = {ss_mixed,      7'b0};
            8'h1C: cpu_dout = {ss_page2,      7'b0};
            8'h1D: cpu_dout = {ss_hires,      7'b0};
            8'h1E: cpu_dout = {ss_altcharset, 7'b0};
            8'h1F: cpu_dout = {ss_80col,      7'b0};

            // IIGS registers
            8'h21: cpu_dout = {ss_monocolor,  7'b0};
            8'h22: cpu_dout = ss_tbcolor;
            8'h29: cpu_dout = ss_newvideo;
            8'h35: cpu_dout = {1'b0, ss_shadow};
            8'h36: cpu_dout = {ss_cpu_speed,  7'b0};

            // System control
            8'h4E: cpu_dout = {ss_romwrt,     7'b0};
            8'h4F: cpu_dout = {ss_bootrom,    7'b0};

            // STATEREG (packed) — IIGS $C068 layout:
            //   [7]=ALTZP [6]=PAGE2 [5]=RAMRD [4]=RAMWRT
            //   [3]=RDROM(~LCRAM) [2]=LCBNK2 [1]=ROMBANK(0) [0]=INTCXROM
            8'h68: cpu_dout = {ss_altzp,  ss_page2, ss_ramrd, ss_ramwrt,
                               ~ss_lcram, ss_lcbnk2, 1'b0,    ss_intcxrom};

            // BANK_SEL
            8'h73: cpu_dout = {4'b0, ss_bank_sel};

            default: cpu_dout = 8'h00;
        endcase
    end
end

//////////////////////////////////////////////////////////////////////////////////////
// Soft-Switch Write Logic
//////////////////////////////////////////////////////////////////////////////////////

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        // Power-on defaults — see design doc §10.
        ss_80store    <= 1'b0;
        ss_ramrd      <= 1'b0;
        ss_ramwrt     <= 1'b0;
        ss_intcxrom   <= 1'b0;
        ss_altzp      <= 1'b0;
        ss_intc3rom   <= 1'b0;
        ss_80col      <= 1'b0;
        ss_altcharset <= 1'b0;

        ss_text       <= 1'b1;  // Boot in text mode
        ss_mixed      <= 1'b0;
        ss_page2      <= 1'b0;
        ss_hires      <= 1'b0;
        ss_an0        <= 1'b1;
        ss_an1        <= 1'b1;
        ss_an2        <= 1'b1;
        ss_dhires     <= 1'b0;

        ss_monocolor  <= 1'b0;
        ss_tbcolor    <= 8'hF0;  // white-on-black default
        ss_newvideo   <= 8'h00;

        ss_bank_sel   <= 4'h0;

        ss_lcram       <= 1'b0;
        ss_lcbnk2      <= 1'b1;
        ss_lcwrt       <= 1'b0;
        ss_lc_prewrite <= 1'b0;

        ss_bootrom    <= 1'b1;   // Boot overlay active
        ss_romwrt     <= 1'b0;
        ss_shadow     <= 7'b0;
        ss_cpu_speed  <= 1'b0;
    end else if (cpu_phi) begin

        // ---------------- Writable IIGS registers ----------------

        // $C021 MONOCOLOR — bit 7 only
        if (addr_ss_monocolor && !cpu_rw)
            ss_monocolor <= cpu_din[7];

        // $C022 TBCOLOR — full byte
        if (addr_ss_tbcolor && !cpu_rw)
            ss_tbcolor <= cpu_din;

        // $C029 NEWVIDEO — full byte (RMW; reserved bits preserved)
        if (addr_ss_newvideo && !cpu_rw)
            ss_newvideo <= cpu_din;

        // $C035 SHADOW — bits [6:0]
        if (addr_ss_shadow && !cpu_rw)
            ss_shadow <= cpu_din[6:0];

        // $C036 CYAREG — bit 7
        if (addr_ss_cyareg && !cpu_rw)
            ss_cpu_speed <= cpu_din[7];

        // $C04E ROMWRT — bit 7
        if (addr_ss_romwrt && !cpu_rw)
            ss_romwrt <= cpu_din[7];

        // $C04F BOOTROM — bit 7
        if (addr_ss_bootrom && !cpu_rw)
            ss_bootrom <= cpu_din[7];

        // ---------------- Strobe groups ----------------

        // $C000-$C00F — auxiliary memory strobes
        //
        // $C000 is shared with keyboard data (read). For reads to $C000
        // the keyboard module returns the key byte; we must not strobe
        // CLR80COL on those reads. For writes to $C000 we still strobe.
        if (addr_ss_aux && !(cpu_rw && (cpu_addr[7:0] == 8'h00))) begin
            case (ss_idx)
                4'h0: ss_80store    <= 1'b0;
                4'h1: ss_80store    <= 1'b1;
                4'h2: ss_ramrd      <= 1'b0;
                4'h3: ss_ramrd      <= 1'b1;
                4'h4: ss_ramwrt     <= 1'b0;
                4'h5: ss_ramwrt     <= 1'b1;
                4'h6: ss_intcxrom   <= 1'b0;
                4'h7: ss_intcxrom   <= 1'b1;
                4'h8: ss_altzp      <= 1'b0;
                4'h9: ss_altzp      <= 1'b1;
                4'hA: ss_intc3rom   <= 1'b0;
                4'hB: ss_intc3rom   <= 1'b1;
                4'hC: ss_80col      <= 1'b0;
                4'hD: ss_80col      <= 1'b1;
                4'hE: ss_altcharset <= 1'b0;
                4'hF: ss_altcharset <= 1'b1;
            endcase
        end

        // $C050-$C05F — video mode strobes
        if (addr_ss_vid) begin
            case (ss_idx)
                4'h0: ss_text   <= 1'b0;
                4'h1: ss_text   <= 1'b1;
                4'h2: ss_mixed  <= 1'b0;
                4'h3: ss_mixed  <= 1'b1;
                4'h4: ss_page2  <= 1'b0;
                4'h5: ss_page2  <= 1'b1;
                4'h6: ss_hires  <= 1'b0;
                4'h7: ss_hires  <= 1'b1;
                4'h8: ss_an0    <= 1'b0;
                4'h9: ss_an0    <= 1'b1;
                4'hA: ss_an1    <= 1'b0;
                4'hB: ss_an1    <= 1'b1;
                4'hC: ss_an2    <= 1'b0;
                4'hD: ss_an2    <= 1'b1;
                4'hE: ss_dhires <= 1'b1;  // $C05E (SETAN3) → DHIRES on
                4'hF: ss_dhires <= 1'b0;  // $C05F (CLRAN3) → DHIRES off
            endcase
        end

        // $C073 BANK_SEL — 4-bit write
        if (addr_ss_bank && !cpu_rw)
            ss_bank_sel <= cpu_din[3:0];

        // ---------------- Language Card ($C080-$C08F) ----------------
        //
        // addr[3]   : 0 = Bank 2, 1 = Bank 1
        // {addr[1], addr[0], rw} → 8 cases (4 groups × R/W)
        if (addr_ss_lc) begin
            ss_lcbnk2 <= ~cpu_addr[3];

            case ({cpu_addr[1], cpu_addr[0], cpu_rw})
                // Group 0 (addr[1:0]=00): $C080,$C084,$C088,$C08C
                // Read RAM, write-protect (NEVER arms write).  The read
                // source (ss_lcram) is a function of addr[1:0] only and
                // must NOT depend on read vs. write.
                3'b000: begin   // write
                    ss_lcram       <= 1'b1;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end
                3'b001: begin   // read
                    ss_lcram       <= 1'b1;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end

                // Group 1 (addr[1:0]=01): $C081,$C085,$C089,$C08D
                // Read ROM, write-enable armed by two consecutive reads.
                3'b010: begin   // write — read ROM, reset arm
                    ss_lcram       <= 1'b0;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end
                3'b011: begin   // read
                    ss_lcram       <= 1'b0;
                    if (ss_lc_prewrite)
                        ss_lcwrt <= 1'b1;
                    ss_lc_prewrite <= 1'b1;
                end

                // Group 2 (addr[1:0]=10): $C082,$C086,$C08A,$C08E
                3'b100: begin   // write
                    ss_lcram       <= 1'b0;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end
                3'b101: begin   // read
                    ss_lcram       <= 1'b0;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end

                // Group 3 (addr[1:0]=11): $C083,$C087,$C08B,$C08F
                3'b110: begin   // write
                    ss_lcram       <= 1'b1;
                    ss_lcwrt       <= 1'b0;
                    ss_lc_prewrite <= 1'b0;
                end
                3'b111: begin   // read
                    ss_lcram       <= 1'b1;
                    if (ss_lc_prewrite)
                        ss_lcwrt <= 1'b1;
                    ss_lc_prewrite <= 1'b1;
                end
            endcase
        end

    end // cpu_phi
end

endmodule
