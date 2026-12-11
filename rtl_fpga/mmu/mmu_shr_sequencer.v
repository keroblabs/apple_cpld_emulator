// -----------------------------------------------------------------------------
// mmu_shr_sequencer
//
// IIGS Super Hi-Res pixel-data address sequencer (§9).
//
// Generates 40 SDRAM read addresses per Apple line (160 bytes of pixel
// data, 4 bytes per 32-bit word).  SCB and palette are NOT fetched here —
// the video generator maintains local BRAM copies via CPU write snooping
// (§9.5).
//
// Base: $E1_2000 + L*$A0   when shadow disabled (DMA from $E0/$E1)
//       $01_2000 + L*$A0   when shadow active   (DMA from $00/$01)
// where L = (v_scan_line - 40) >> 1, range 0..199.
//
// VGA lines 0..39 and 440..479 are vertical border: no fetches.
// -----------------------------------------------------------------------------
module mmu_shr_sequencer (
    input  wire        clk,
    input  wire        reset_n,

    input  wire [8:0]  v_scan_line,
    input  wire        shadow_active,  // 1 = video DMA from $00/$01
    input  wire        fetch_advance,  // pulse: a video fetch was granted

    output wire [23:0] shr_logical_addr,
    output wire        shr_line_active
);

    wire line_in_active = (v_scan_line >= 9'd40) && (v_scan_line < 9'd440);

    // Apple line 0..199.  v_scan_line[0]=0 -> refill, =1 -> replay (line-double).
    wire [8:0] apple_line9 = (v_scan_line - 9'd40) >> 1;
    wire [7:0] apple_line  = apple_line9[7:0];
    /* verilator lint_off UNUSEDSIGNAL */
    wire       _unused_al8 = apple_line9[8];
    /* verilator lint_on UNUSEDSIGNAL */

    // L * 160 = L*128 + L*32  ->  {L,7'b0} + {L,5'b0}
    wire [15:0] line_offset = {apple_line, 7'b0} + {3'b0, apple_line, 5'b0};

    wire [7:0] base_bank = shadow_active ? 8'h01 : 8'hE1;
    wire [15:0] base_off = 16'h2000 + line_offset;

    // ---- fetch counter ---------------------------------------------------------
    reg  [8:0] vline_d;
    wire       line_start = (v_scan_line != vline_d);

    reg  [5:0] fetch_idx; // 0..39
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            fetch_idx <= 6'd0;
            vline_d   <= 9'd0;
        end else begin
            vline_d <= v_scan_line;
            if (line_start) begin
                fetch_idx <= 6'd0;
            end else if (fetch_advance && fetch_idx < 6'd40) begin
                fetch_idx <= fetch_idx + 6'd1;
            end
        end
    end

    wire [15:0] word_offset = {8'b0, fetch_idx[5:0], 2'b00}; // 4 bytes per fetch

    assign shr_logical_addr = {base_bank, base_off + word_offset};
    assign shr_line_active  = line_in_active && (fetch_idx < 6'd40);

endmodule
