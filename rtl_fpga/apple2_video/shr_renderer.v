// -----------------------------------------------------------------------------
// shr_renderer — Super Hi-Res 320 / 640 pixel producer
//
// Source: apple2_video_design.md §10.
//
// Per-line setup happens at refill phase (v_scan_line[0]==0).
// SCB byte for the current Apple line is read from scb_bram and latched
// into `scb_reg`.  Pixel data comes from the pixel_fifo (4 bytes per word,
// streamed across 40 words per Apple line — 160 bytes).
//
// 320-mode: each byte → 2 × 4-bit nibbles → 2 × 2 VGA pixels (pixel-doubled
// to fill 640).
// 640-mode: each byte → 4 × 2-bit fields with palette-quadrant offset
// {10, 11, 00, 01}[pos] forming the high two bits of color_idx.
//
// Color-Fill (320 mode only): when scb.color_fill=1 and decoded color_idx
// == 0, substitute the previously-emitted colour.  Resets to black at the
// start of each Apple line.
// -----------------------------------------------------------------------------
module shr_renderer (
    input  wire        clk,
    input  wire        reset_n,

    input  wire        pix_ce,
    input  wire        in_active,
    input  wire        de,
    input  wire [9:0]  hc,
    input  wire [9:0]  vc,
    input  wire [8:0]  v_scan_line,

    input  wire        SW_SHR_EN,
    input  wire        SW_SHR_MONO,

    // SCB read
    output reg  [7:0]  scb_rd_addr,
    input  wire [7:0]  scb_rd_data,

    // Palette read
    output reg  [7:0]  pal_rd_addr,    // {palette_idx, color_idx}
    input  wire [11:0] pal_rd_data,    // RGB444

    // FIFO read
    input  wire [31:0] fifo_dout,
    input  wire        fifo_empty,
    output reg         fifo_pop,

    // Output
    output reg  [11:0] shr_pixel,
    output reg         shr_pixel_valid,

    // Scan-line interrupt (1-clk pulse at start of Apple line, when
    // SCB[L].6 = 1)
    output reg         irq_scanline
);

    // Suppress lint on bits retained for future use / readability ----------
    wire _unused_ok = &{1'b0, v_scan_line[8:1], scb_reg[6], scb_reg[4],
                        apple_line_w[9:8]};

    // -------------------------------------------------------------------------
    // Per-line state
    // -------------------------------------------------------------------------
    reg [7:0] scb_reg;
    wire      res_640    = scb_reg[7];
    wire      color_fill = scb_reg[5];
    wire [3:0] pal_idx   = scb_reg[3:0];

    // -------------------------------------------------------------------------
    // Apple-line tracking
    // -------------------------------------------------------------------------
    wire [9:0] apple_line_w = (vc >= 10'd40 && vc < 10'd440)
                              ? ((vc - 10'd40) >> 1)
                              : 10'h000;
    wire [7:0] apple_line   = apple_line_w[7:0];
    wire       refill_phase = ~v_scan_line[0];

    // Detect rising edge of refill at start of each Apple line
    reg [9:0] vc_prev;
    wire new_line_start = in_active && (hc == 10'd0) && (pix_ce) && refill_phase
                          && (vc != vc_prev);

    // -------------------------------------------------------------------------
    // Byte / pixel tracking within an Apple line
    //
    // 320 mode: 80 nibbles/line  → 2 VGA px each = 640
    // 640 mode: 160 pixels/line × 4 = ... wait: 160 bytes × 4 fields = 640 px
    // -------------------------------------------------------------------------
    reg [1:0] bidx;          // byte within FIFO word
    reg [1:0] sub_pos;       // sub-position within byte (0..3 for 640, 0..1 for 320)
    reg       half_px;       // 0/1 pixel-double for 320 mode

    wire [7:0] cur_byte = (bidx == 2'd0) ? fifo_dout[7:0]
                         :(bidx == 2'd1) ? fifo_dout[15:8]
                         :(bidx == 2'd2) ? fifo_dout[23:16]
                                         : fifo_dout[31:24];

    // -------------------------------------------------------------------------
    // Color-Fill previous colour register
    // -------------------------------------------------------------------------
    reg [3:0] prev_color_320;

    // -------------------------------------------------------------------------
    // Decode current sub-pixel → {pal_quad, color_idx} -----------------------
    // -------------------------------------------------------------------------
    reg [3:0] color_idx;
    reg [1:0] pal_quad;        // upper 2 bits of effective color_idx in 640

    always @* begin
        if (res_640) begin
            // 640 mode: 4 fields per byte, MSB-first
            case (sub_pos)
                2'd0: begin pal_quad = 2'b10; color_idx = {2'b00, cur_byte[7:6]}; end
                2'd1: begin pal_quad = 2'b11; color_idx = {2'b00, cur_byte[5:4]}; end
                2'd2: begin pal_quad = 2'b00; color_idx = {2'b00, cur_byte[3:2]}; end
                2'd3: begin pal_quad = 2'b01; color_idx = {2'b00, cur_byte[1:0]}; end
            endcase
        end else begin
            // 320 mode: 2 nibbles, high first
            pal_quad = 2'b00;
            color_idx = sub_pos[0] ? cur_byte[3:0] : cur_byte[7:4];
        end
    end

    // Palette address: {pal_idx, color_idx_or_quadrant}
    wire [3:0] effective_color_320 =
        (color_fill && (color_idx == 4'h0)) ? prev_color_320 : color_idx;

    wire [3:0] eff_lookup_color = res_640
        ? {pal_quad, color_idx[1:0]}
        : effective_color_320;

    // -------------------------------------------------------------------------
    // SCB address — read SCB[apple_line] continuously; latch at line start
    // -------------------------------------------------------------------------
    always @* begin
        scb_rd_addr = apple_line;
        pal_rd_addr = {pal_idx, eff_lookup_color};
    end

    // -------------------------------------------------------------------------
    // Sequential pipeline
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            bidx            <= 2'd0;
            sub_pos         <= 2'd0;
            half_px         <= 1'b0;
            fifo_pop        <= 1'b0;
            scb_reg         <= 8'h00;
            prev_color_320  <= 4'h0;
            shr_pixel       <= 12'h000;
            shr_pixel_valid <= 1'b0;
            irq_scanline    <= 1'b0;
            vc_prev         <= 10'h3FF;
        end else begin
            fifo_pop     <= 1'b0;
            irq_scanline <= 1'b0;

            // At start of each Apple line in active band, latch SCB and
            // optionally fire scan-line IRQ.
            if (new_line_start) begin
                scb_reg        <= scb_rd_data;
                prev_color_320 <= 4'h0;
                bidx           <= 2'd0;
                sub_pos         <= 2'd0;
                half_px        <= 1'b0;
                vc_prev        <= vc;
                if (scb_rd_data[6]) irq_scanline <= 1'b1;
            end

            // At start of every VGA line in active band reset trackers
            if (pix_ce && (hc == 10'd0) && in_active) begin
                bidx     <= 2'd0;
                sub_pos  <= 2'd0;
                half_px  <= 1'b0;
            end

            if (pix_ce && de && in_active && SW_SHR_EN) begin
                if (fifo_empty) begin
                    shr_pixel_valid <= 1'b1;
                end else begin
                    shr_pixel_valid <= 1'b1;

                    if (SW_SHR_MONO) begin
                        // Monochrome policy: green-on-black using
                        // color_idx[0] as intensity (TBD per design §10.6).
                        shr_pixel <= color_idx[0] ? 12'h0F0 : 12'h000;
                    end else begin
                        shr_pixel <= pal_rd_data;
                    end

                    // Color-fill bookkeeping (320 mode only)
                    if (!res_640) begin
                        prev_color_320 <= effective_color_320;
                    end

                    // ----------------------------------------------------
                    // Advance trackers
                    // ----------------------------------------------------
                    if (res_640) begin
                        // 1 VGA px = 1 SHR pixel
                        if (sub_pos == 2'd3) begin
                            sub_pos <= 2'd0;
                            if (bidx == 2'd3) begin
                                bidx     <= 2'd0;
                                fifo_pop <= 1'b1;
                            end else begin
                                bidx <= bidx + 2'd1;
                            end
                        end else begin
                            sub_pos <= sub_pos + 2'd1;
                        end
                    end else begin
                        // 320 mode: 2 VGA px per SHR pixel
                        if (!half_px) begin
                            half_px <= 1'b1;
                        end else begin
                            half_px <= 1'b0;
                            if (sub_pos == 2'd1) begin
                                sub_pos <= 2'd0;
                                if (bidx == 2'd3) begin
                                    bidx     <= 2'd0;
                                    fifo_pop <= 1'b1;
                                end else begin
                                    bidx <= bidx + 2'd1;
                                end
                            end else begin
                                sub_pos <= sub_pos + 2'd1;
                            end
                        end
                    end
                end
            end else begin
                shr_pixel_valid <= 1'b0;
            end
        end
    end

endmodule
