// -----------------------------------------------------------------------------
// mmu_video_addr
//
// Legacy (Apple IIe) video-DMA address generator (§8).
//
// Generates a logical address (pre-shuffle) for the next byte-quad of the
// current scan line.  The shuffle in mmu_addr_shuffle remaps these into
// SDRAM physical addresses such that a single 32-bit read returns
// { MAIN[n+1], AUX[n+1], MAIN[n], AUX[n] }.
//
// The byte counter advances by 4 per granted fetch (one 32-bit word) and
// resets at the start of each Apple line (v_scan_line[0] rising edge,
// caught here on `line_start`).
//
// SCB and palette are NOT handled here — those are managed by the video
// generator via CPU write snooping (§9.5).
// -----------------------------------------------------------------------------
module mmu_video_addr (
    input  wire        clk,
    input  wire        reset_n,

    input  wire [8:0]  v_scan_line,
    input  wire        SW_PAGE2,
    input  wire        SW_HIRES_eff,   // post mixed-mode override
    input  wire        SW_TEXT_eff,    // post mixed-mode override

    input  wire        fetch_advance,  // pulse: a video fetch was granted

    output wire [23:0] video_logical_addr, // bank $00 / $01, raw (pre-shuffle)
    output wire [2:0]  video_char_line
);

    // §8.1 LoRes / Text base
    wire [15:0] base_text = {
        4'b0000,
        SW_PAGE2, ~SW_PAGE2,
        v_scan_line[6:4],
        v_scan_line[8:7], v_scan_line[8:7],
        3'b000
    };

    // §8.2 HiRes / DHiRes base
    wire [15:0] base_hires = {
        1'b0,
        SW_PAGE2, ~SW_PAGE2,
        v_scan_line[3:1],
        v_scan_line[6:4],
        v_scan_line[8:7], v_scan_line[8:7],
        3'b000
    };

    wire [15:0] base = SW_HIRES_eff ? base_hires : base_text;

    // char-row bits: text/lores from scan line, hires forced to 0
    assign video_char_line = SW_TEXT_eff ? v_scan_line[3:1] : 3'b000;

    // ---- fetch counter ---------------------------------------------------------
    reg  [8:0] vline_d;
    wire       line_start = (v_scan_line != vline_d); // any scan-line change

    reg  [5:0] fetch_idx; // 0..39 (40 fetches per Apple line)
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

    // Each fetch advances by 4 bytes (32-bit word).
    wire [15:0] offset = {8'b0, fetch_idx[5:0], 2'b00}; // *4

    assign video_logical_addr = {8'h00, base + offset};

endmodule
