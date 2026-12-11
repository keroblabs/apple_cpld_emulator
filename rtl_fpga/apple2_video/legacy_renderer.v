// -----------------------------------------------------------------------------
// legacy_renderer — TEXT40 / TEXT80 / LORES / HIRES / DHIRES pixel producer
//
// Source: apple2_video_design.md §9.
//
// Pixel pacing: one VGA pixel per `pix_ce`.  The renderer maintains an
// internal "Apple-pixel index" within the 280 (HIRES/TEXT40/LORES) or 560
// (TEXT80/DHIRES) Apple-pixel line.  In the lower-resolution modes each
// Apple pixel is emitted twice (2 pix_ce per Apple pixel).
//
// FIFO words arrive in (MAIN+1, AUX+1, MAIN+0, AUX+0) order per memory
// design §6.  Within a word, byte index `bidx` advances as bytes are
// consumed:
//
//   TEXT40 / LORES / HIRES : 2 MAIN bytes per word, AUX ignored.
//      Sequence : MAIN+0 → MAIN+1.
//   TEXT80                 : alternates AUX (even col) / MAIN (odd col).
//      Sequence : AUX+0 → MAIN+0 → AUX+1 → MAIN+1.
//   DHIRES                 : 4 bytes interleaved AUX/MAIN.
//      Sequence : AUX+0 → MAIN+0 → AUX+1 → MAIN+1 (LSB-first per byte).
//
// HIRES artifact colour:
//   We implement the simple 6-colour palette using a 4-bit sliding window
//   over the bit-stream plus the per-byte palette bit (`hi_bit`, bit 7).
//   Isolated single-pixel patterns become Purple/Green (hi_bit=0) or
//   Blue/Orange (hi_bit=1); two-or-more adjacent ones become White.  This
//   matches the table in apple2-standard-video-reference.md §6.2.
// -----------------------------------------------------------------------------
module legacy_renderer (
    input  wire        clk,
    input  wire        reset_n,

    input  wire        pix_ce,
    input  wire        in_active,       // active Apple-paint VGA band
    input  wire        de,              // VGA data-enable
    input  wire        h_active,        // hc < 640
    input  wire [9:0]  hc,              // for left/right border decisions

    // Mode selectors (post mixed-mode override)
    input  wire        SW_HIRES_in,
    input  wire        SW_TEXT_in,
    input  wire        SW_80VID,
    input  wire        SW_AN3,
    input  wire        SW_ALTCHAR,
    input  wire [7:0]  SW_TBCOLOR,
    input  wire [2:0]  video_char_line,

    // FIFO read interface
    input  wire [31:0] fifo_dout,
    input  wire        fifo_empty,
    output reg         fifo_pop,

    // Character ROM (combinational addr; q registered, 1-clk latency)
    output reg  [11:0] char_rom_addr,
    output reg         char_rom_rden,
    input  wire [7:0]  char_rom_q,

    // Flash clock (~2 Hz)
    input  wire        flash_clk,

    // Output pixel
    output reg  [3:0]  legacy_pixel,
    output reg         legacy_pixel_valid
);

    // -------------------------------------------------------------------------
    // Mode decode
    // -------------------------------------------------------------------------
    wire mode_text40 =  SW_TEXT_in && !SW_80VID;
    wire mode_text80 =  SW_TEXT_in &&  SW_80VID;
    wire mode_lores  = !SW_TEXT_in && !SW_HIRES_in;
    wire mode_hires  =  SW_HIRES_in && !(SW_80VID && SW_AN3);
    wire mode_dhires =  SW_HIRES_in &&  (SW_80VID && SW_AN3);

    // Apple-pixel resolution: 1 (560/line) for TEXT80/DHIRES, 0 (280/line)
    // for the others.  In hi-res-Apple modes each Apple pixel = 1 VGA px;
    // in lo-res-Apple modes each Apple pixel = 2 VGA px (line-stretch).
    wire double_px = mode_text40 || mode_lores || mode_hires;

    // -------------------------------------------------------------------------
    // Word/byte tracking
    //
    // Per Apple line:
    //   double_px=1 : 40 bytes per line (HIRES/TEXT40/LORES).  Two bytes per
    //                 FIFO word (MAIN+0, MAIN+1) → 20 words per line.
    //   double_px=0 : 80 bytes per line (TEXT80/DHIRES).  Four bytes per word
    //                 → 20 words per line.
    //
    // Either way 20 words / Apple line, matching memory doc §8.
    // -------------------------------------------------------------------------
    reg [1:0] bidx;          // byte index inside the current 32-bit word
    reg [2:0] bit_in_byte;   // 0..6 bit within current 7-pixel group
    reg       half_px;       // 0/1 within the 2× stretch for double_px modes

    // Select current byte from FIFO word per mode/sequence.
    //
    // Word layout (memory §6): { MAIN+1 [31:24], AUX+1 [23:16],
    //                            MAIN+0 [15:8],  AUX+0 [7:0]  }
    //
    //   double_px=1     : MAIN+0, MAIN+1                (TEXT40 / LORES / HIRES)
    //   TEXT80 / DHIRES : AUX+0, MAIN+0, AUX+1, MAIN+1
    // -------------------------------------------------------------------
    reg [7:0] cur_byte;
    always @* begin
        if (double_px) begin
            cur_byte = bidx[0] ? fifo_dout[31:24] : fifo_dout[15:8];
        end else begin
            case (bidx)
                2'b00:   cur_byte = fifo_dout[7:0];
                2'b01:   cur_byte = fifo_dout[15:8];
                2'b10:   cur_byte = fifo_dout[23:16];
                default: cur_byte = fifo_dout[31:24];
            endcase
        end
    end

    // -------------------------------------------------------------------------
    // Character ROM address (TEXT modes)
    //
    //   addr[11]   = SW_ALTCHAR
    //   addr[10]   = b7 & ~flash_clk
    //   addr[9]    = b6 & (b7 | SW_ALTCHAR)
    //   addr[8:3]  = b[5:0]
    //   addr[2:0]  = video_char_line
    // -------------------------------------------------------------------------
    always @* begin
        char_rom_rden = SW_TEXT_in;
        char_rom_addr = {
            SW_ALTCHAR,
            cur_byte[7] & ~flash_clk,
            cur_byte[6] & (cur_byte[7] | SW_ALTCHAR),
            cur_byte[5:0],
            video_char_line[2:0]
        };
    end

    // 4-bit HIRES sliding-window for NTSC artifact.
    //
    // win[1] is the "current" pixel.  win[0]/win[2] are the immediate
    // neighbours; win[3] is older history (kept for future smoothing).
    //
    //   current = 0               → Black
    //   current = 1, neighbour=1  → White
    //   isolated 1, hi_bit=0, even col → Purple
    //   isolated 1, hi_bit=0, odd  col → Green
    //   isolated 1, hi_bit=1, even col → Medium Blue
    //   isolated 1, hi_bit=1, odd  col → Orange
    // -------------------------------------------------------------------
    reg [3:0] hires_window;
    reg       col_parity;    // 0=even column, 1=odd

    wire      hi_bit = cur_byte[7];   // palette bit (b7) of current byte

    reg [3:0] hires_pix;
    always @* begin
        if (hires_window[1] == 1'b0)
            hires_pix = 4'h0;
        else if (hires_window[2] | hires_window[0])
            hires_pix = 4'hF;
        else if (!hi_bit &&  col_parity) hires_pix = 4'h3;     // Purple
        else if (!hi_bit && !col_parity) hires_pix = 4'hC;     // Green
        else if ( hi_bit &&  col_parity) hires_pix = 4'h6;     // Medium Blue
        else                             hires_pix = 4'h9;     // Orange
    end

    // -------------------------------------------------------------------------
    // Per-pix_ce pixel production
    // -------------------------------------------------------------------------
    reg [6:0] glyph_row;     // latched char_rom output, 7-pixel row
    reg       glyph_loaded;  // glyph_row valid for current char cell

    reg [9:0] line_h;        // VGA-pixel index within current line (0..639)

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            bidx           <= 2'd0;
            bit_in_byte    <= 3'd0;
            half_px        <= 1'b0;
            fifo_pop       <= 1'b0;
            legacy_pixel   <= 4'h0;
            legacy_pixel_valid <= 1'b0;
            hires_window   <= 4'h0;
            col_parity     <= 1'b0;
            glyph_row      <= 7'h00;
            glyph_loaded   <= 1'b0;
            line_h         <= 10'd0;
        end else begin
            fifo_pop <= 1'b0;

            // Reset trackers at start of each VGA line
            if (pix_ce && (hc == 10'd0)) begin
                bidx        <= 2'd0;
                bit_in_byte <= 3'd0;
                half_px     <= 1'b0;
                line_h      <= 10'd0;
                glyph_loaded<= 1'b0;
                col_parity  <= 1'b0;
            end else if (pix_ce && h_active) begin
                line_h <= line_h + 10'd1;
            end

            if (pix_ce && de && in_active) begin
                // 40-pixel horizontal border on each side for double_px
                // modes (560 used out of 640).  Single_px modes use 560
                // too (80×7 = 560).  Outside that band emit black.
                if ((line_h < 10'd40) || (line_h >= 10'd600)) begin
                    legacy_pixel       <= 4'h0;
                    legacy_pixel_valid <= 1'b1;
                end else if (fifo_empty) begin
                    // FIFO under-run: freeze last pixel
                    legacy_pixel_valid <= 1'b1;
                end else begin
                    legacy_pixel_valid <= 1'b1;

                    // ----------------------------------------------------
                    // Mode-specific pixel
                    // ----------------------------------------------------
                    if (SW_TEXT_in) begin
                        // TEXT: glyph bit by bit, fg/bg from SW_TBCOLOR
                        if (glyph_row[bit_in_byte])
                            legacy_pixel <= SW_TBCOLOR[7:4];
                        else
                            legacy_pixel <= SW_TBCOLOR[3:0];
                    end else if (mode_lores) begin
                        // LORES: top nibble for rows 0..3, bottom for 4..7
                        if (video_char_line[2])
                            legacy_pixel <= cur_byte[7:4];
                        else
                            legacy_pixel <= cur_byte[3:0];
                    end else if (mode_hires) begin
                        legacy_pixel <= hires_pix;
                    end else begin
                        // DHIRES: 4-bit sliding window over the bit stream
                        legacy_pixel <= hires_window;
                    end

                    // ----------------------------------------------------
                    // Advance trackers
                    // ----------------------------------------------------
                    if (double_px && !half_px) begin
                        half_px <= 1'b1;
                    end else begin
                        half_px    <= 1'b0;
                        col_parity <= ~col_parity;
                        // Shift artifact window: { older, cur, next }
                        hires_window <= {hires_window[2:0],
                                         (bit_in_byte == 3'd6) ? 1'b0
                                                               : cur_byte[bit_in_byte+1]};

                        if (bit_in_byte == 3'd6) begin
                            bit_in_byte <= 3'd0;
                            glyph_loaded <= 1'b0;
                            // Advance byte index
                            if (bidx == (double_px ? 2'd1 : 2'd3)) begin
                                bidx     <= 2'd0;
                                fifo_pop <= 1'b1;        // consume word
                            end else begin
                                bidx <= bidx + 2'd1;
                            end
                        end else begin
                            bit_in_byte <= bit_in_byte + 3'd1;
                        end
                    end

                    // Latch glyph row from char ROM on first cycle of cell
                    if (SW_TEXT_in && !glyph_loaded) begin
                        glyph_row    <= char_rom_q[6:0];
                        glyph_loaded <= 1'b1;
                    end
                end
            end else begin
                legacy_pixel_valid <= 1'b0;
            end
        end
    end

    // Suppress unused lint on signals retained for future use / readability
    wire _unused_ok = &{1'b0, char_rom_q[7], mode_text80, mode_dhires};

endmodule
