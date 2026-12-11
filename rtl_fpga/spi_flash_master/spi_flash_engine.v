// -----------------------------------------------------------------------------
// spi_flash_engine — SPI master FSM, SCLK divider, bit/byte counters,
// MISO synchronizer, CS-line MUX, and SRAM access vectors for
// spi_flash_master.
//
// Implements Mode 0 (CPOL=0, CPHA=0), MSB-first.
//
// Command dispatch (cmd_sram[0]):
//   0x02 page-program     : CMD + 3-byte ADDR + 256 TX bytes (temp SRAM)
//   0x03 read-data        : CMD + 3-byte ADDR + RX cmd_sram[4:5] bytes
//                           into temp SRAM (wraps mod 4096)
//   0x04 write-disable    : CMD
//   0x05 read-status      : CMD + 1 RX byte → cmd_sram[1]
//   0x06 write-enable     : CMD
//   0x20 sector-erase     : CMD + 3-byte ADDR
//   0x60 chip-erase       : CMD
//   other (illegal)       : CMD only (CS still toggled cleanly)
//
// Design reference: docs/docs_design/spi_flash_master_design.md §5 + §7
// -----------------------------------------------------------------------------
module spi_flash_engine (
    input  wire        clk,
    input  wire        reset_n,

    // Control / status interface (to regs block)
    input  wire        go_pulse,
    input  wire [1:0]  cs_idx,
    input  wire [7:0]  clkdiv,
    output reg         busy,

    // SRAM read-data (from the BRAMs via the parent mux)
    input  wire [7:0]  temp_q,
    input  wire [7:0]  cmd_q,

    // SRAM access vectors (the parent mux feeds these to the BRAMs
    // whenever busy=1).
    output reg  [11:0] eng_temp_addr,
    output reg  [7:0]  eng_temp_d,
    output reg         eng_temp_wren,
    output reg         eng_temp_rden,

    output reg  [3:0]  eng_cmd_addr,
    output reg  [7:0]  eng_cmd_d,
    output reg         eng_cmd_wren,
    output reg         eng_cmd_rden,

    // SPI pads
    input  wire        m_spi_miso,
    output wire        m_spi_mosi,
    output wire        m_spi_sclk,
    output wire        m_spi_cs0,
    output wire        m_spi_cs1,
    output wire        m_spi_cs2,
    output wire        m_spi_cs3
);

    // -------------------------------------------------------------------------
    // State encoding
    // -------------------------------------------------------------------------
    localparam [3:0]
        S_IDLE        = 4'd0,
        S_CS_SETUP    = 4'd1,
        S_FETCH_REQ   = 4'd2,
        S_FETCH_LAT   = 4'd3,
        S_SHIFT       = 4'd4,
        S_COMMIT      = 4'd5,
        S_NEXT        = 4'd6,
        S_SIZE_HI_REQ = 4'd7,
        S_SIZE_HI_LAT = 4'd8,
        S_SIZE_LO_REQ = 4'd9,
        S_SIZE_LO_LAT = 4'd10,
        S_CS_HOLD     = 4'd11,
        S_CS_DEASRT   = 4'd12;

    // Phase encoding (for SCLK-active phases only; SIZE_FETCH is a
    // distinct sub-FSM)
    localparam [1:0]
        PH_CMD     = 2'd0,
        PH_ADDR    = 2'd1,
        PH_TX_DATA = 2'd2,
        PH_RX_DATA = 2'd3;

    // Opcode constants for dispatch
    localparam [7:0]
        OP_PROGRAM     = 8'h02,
        OP_READ        = 8'h03,
        OP_WRITE_DIS   = 8'h04,
        OP_READ_STAT   = 8'h05,
        OP_WRITE_EN    = 8'h06,
        OP_SECTOR_ER   = 8'h20,
        OP_CHIP_ER     = 8'h60;

    // -------------------------------------------------------------------------
    // State registers
    // -------------------------------------------------------------------------
    reg [3:0]  state;
    reg [1:0]  phase_id;
    reg [15:0] byte_cnt;
    reg [15:0] phase_count;        // total bytes in current phase
    reg [3:0]  bit_cnt;            // 0..8 (4-bit so the ==8 comparison works)
    reg [7:0]  sclk_cnt;           // SCLK divider counter
    reg        sclk_q;             // registered SCLK output
    reg [7:0]  tx_shift, rx_shift; // bit-serial registers
    reg [7:0]  opcode;             // latched cmd_sram[0]
    reg [3:0]  temp_base;          // snapshot of cmd_sram[2][3:0]
    reg [7:0]  rx_size_hi;         // snapshot of cmd_sram[4] (high byte of
                                   // 16-bit RX byte count for opcode 0x03;
                                   // the low byte is consumed directly from
                                   // cmd_q in S_SIZE_LO_LAT)
    reg [11:0] temp_eng_addr;      // engine pointer for RX_DATA dest (0x03)
    reg [1:0]  cs_idx_lat;         // latched cs_idx at go_pulse

    // -------------------------------------------------------------------------
    // MISO synchronizer (2-stage)
    // -------------------------------------------------------------------------
    reg [1:0] miso_sync_r;
    wire      miso_sync = miso_sync_r[1];

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) miso_sync_r <= 2'b00;
        else          miso_sync_r <= {miso_sync_r[0], m_spi_miso};
    end

    // -------------------------------------------------------------------------
    // SCLK divider
    // -------------------------------------------------------------------------
    wire timed_state = (state == S_SHIFT)    || (state == S_CS_SETUP) ||
                       (state == S_CS_HOLD)  || (state == S_CS_DEASRT);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            sclk_cnt <= 8'h00;
        end else if (!timed_state || sclk_cnt == clkdiv) begin
            sclk_cnt <= 8'h00;
        end else begin
            sclk_cnt <= sclk_cnt + 8'h01;
        end
    end

    wire sclk_tick = timed_state && (sclk_cnt == clkdiv);

    // -------------------------------------------------------------------------
    // Continuous SPI outputs
    // -------------------------------------------------------------------------
    wire cs_active = (state != S_IDLE) && (state != S_CS_DEASRT);

    assign m_spi_mosi = (state == S_SHIFT) ? tx_shift[7] : 1'b0;
    assign m_spi_sclk = (state == S_SHIFT) ? sclk_q      : 1'b0;
    assign m_spi_cs0  = !(cs_active && (cs_idx_lat == 2'd0));
    assign m_spi_cs1  = !(cs_active && (cs_idx_lat == 2'd1));
    assign m_spi_cs2  = !(cs_active && (cs_idx_lat == 2'd2));
    assign m_spi_cs3  = !(cs_active && (cs_idx_lat == 2'd3));

    // -------------------------------------------------------------------------
    // SRAM access vectors (combinational from current state)
    // -------------------------------------------------------------------------
    always @(*) begin
        eng_temp_addr = 12'h000;
        eng_temp_d    = 8'h00;
        eng_temp_wren = 1'b0;
        eng_temp_rden = 1'b0;

        eng_cmd_addr  = 4'h0;
        eng_cmd_d     = 8'h00;
        eng_cmd_wren  = 1'b0;
        eng_cmd_rden  = 1'b0;

        case (state)
            S_FETCH_REQ: begin
                case (phase_id)
                    PH_CMD: begin
                        eng_cmd_addr = 4'h0;
                        eng_cmd_rden = 1'b1;
                    end
                    PH_ADDR: begin
                        // cmd_sram[1 + byte_cnt[1:0]]
                        eng_cmd_addr = 4'h1 + {2'b00, byte_cnt[1:0]};
                        eng_cmd_rden = 1'b1;
                    end
                    PH_TX_DATA: begin
                        // temp_sram[{temp_base, byte_cnt[7:0]}]
                        eng_temp_addr = {temp_base, byte_cnt[7:0]};
                        eng_temp_rden = 1'b1;
                    end
                    PH_RX_DATA: begin
                        // No fetch — tx_shift loaded with 0 in S_FETCH_LAT.
                    end
                    default: ;
                endcase
            end

            S_SIZE_HI_REQ: begin
                eng_cmd_addr = 4'h4;
                eng_cmd_rden = 1'b1;
            end

            S_SIZE_LO_REQ: begin
                eng_cmd_addr = 4'h5;
                eng_cmd_rden = 1'b1;
            end

            S_COMMIT: begin
                if (opcode == OP_READ_STAT) begin
                    // Read-status: write returned byte to cmd_sram[1]
                    eng_cmd_addr = 4'h1;
                    eng_cmd_d    = rx_shift;
                    eng_cmd_wren = 1'b1;
                end else begin
                    // Read-data (0x03): write to temp_sram[temp_eng_addr]
                    eng_temp_addr = temp_eng_addr;
                    eng_temp_d    = rx_shift;
                    eng_temp_wren = 1'b1;
                end
            end

            default: ;
        endcase
    end

    // -------------------------------------------------------------------------
    // Main FSM
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state         <= S_IDLE;
            phase_id      <= PH_CMD;
            byte_cnt      <= 16'h0000;
            phase_count   <= 16'h0000;
            bit_cnt       <= 4'h0;
            sclk_q        <= 1'b0;
            tx_shift      <= 8'h00;
            rx_shift      <= 8'h00;
            opcode        <= 8'h00;
            temp_base     <= 4'h0;
            rx_size_hi    <= 8'h00;
            temp_eng_addr <= 12'h000;
            cs_idx_lat    <= 2'h0;
            busy          <= 1'b0;
        end else begin
            case (state)
                // ----------------------------------------------------------- IDLE
                S_IDLE: begin
                    sclk_q <= 1'b0;
                    if (go_pulse) begin
                        cs_idx_lat  <= cs_idx;
                        busy        <= 1'b1;
                        phase_id    <= PH_CMD;
                        phase_count <= 16'h0001;
                        byte_cnt    <= 16'h0000;
                        state       <= S_CS_SETUP;
                    end
                end

                // ----------------------------------------------------------- CS_SETUP
                S_CS_SETUP: begin
                    if (sclk_tick) state <= S_FETCH_REQ;
                end

                // ----------------------------------------------------------- FETCH_REQ
                S_FETCH_REQ: begin
                    // rden asserted combinationally above. q is valid on
                    // the next posedge.
                    state <= S_FETCH_LAT;
                end

                // ----------------------------------------------------------- FETCH_LAT
                S_FETCH_LAT: begin
                    // Capture q into tx_shift / snapshot registers.
                    case (phase_id)
                        PH_CMD: begin
                            tx_shift <= cmd_q;
                            opcode   <= cmd_q;
                        end
                        PH_ADDR: begin
                            tx_shift <= cmd_q;
                            if (byte_cnt == 16'h0001) begin
                                // cmd_sram[2] (second ADDR byte) -> ADDR[15:8]
                                temp_base <= cmd_q[3:0];
                            end
                        end
                        PH_TX_DATA: tx_shift <= temp_q;
                        PH_RX_DATA: tx_shift <= 8'h00;
                        default:    tx_shift <= 8'h00;
                    endcase
                    bit_cnt <= 4'h0;
                    sclk_q  <= 1'b0;
                    state   <= S_SHIFT;
                end

                // ----------------------------------------------------------- SHIFT
                S_SHIFT: begin
                    if (sclk_tick) begin
                        if (sclk_q == 1'b0) begin
                            // About to rise: slave samples MOSI on this edge;
                            // we sample MISO simultaneously.
                            sclk_q   <= 1'b1;
                            rx_shift <= {rx_shift[6:0], miso_sync};
                            bit_cnt  <= bit_cnt + 4'h1;
                        end else begin
                            // About to fall: check byte boundary, else shift TX.
                            sclk_q <= 1'b0;
                            if (bit_cnt == 4'd8) begin
                                if (phase_id == PH_RX_DATA) state <= S_COMMIT;
                                else                        state <= S_NEXT;
                            end else begin
                                tx_shift <= {tx_shift[6:0], 1'b0};
                            end
                        end
                    end
                end

                // ----------------------------------------------------------- COMMIT
                S_COMMIT: begin
                    // wren asserted combinationally above.
                    // For read-data (0x03), advance the engine-side temp
                    // pointer (wraps mod 4096 by 12-bit truncation).
                    if (opcode != OP_READ_STAT) begin
                        temp_eng_addr <= temp_eng_addr + 12'h001;
                    end
                    state <= S_NEXT;
                end

                // ----------------------------------------------------------- NEXT
                S_NEXT: begin
                    if ((byte_cnt + 16'h0001) < phase_count) begin
                        // Stay in the same phase, advance to next byte.
                        byte_cnt <= byte_cnt + 16'h0001;
                        state    <= S_FETCH_REQ;
                    end else begin
                        // Phase complete — dispatch to next phase per §7.2.
                        byte_cnt <= 16'h0000;
                        case (phase_id)
                            PH_CMD: begin
                                case (opcode)
                                    OP_PROGRAM,
                                    OP_READ,
                                    OP_SECTOR_ER: begin
                                        phase_id    <= PH_ADDR;
                                        phase_count <= 16'h0003;
                                        state       <= S_FETCH_REQ;
                                    end
                                    OP_READ_STAT: begin
                                        phase_id    <= PH_RX_DATA;
                                        phase_count <= 16'h0001;
                                        state       <= S_FETCH_REQ;
                                    end
                                    OP_WRITE_DIS,
                                    OP_WRITE_EN,
                                    OP_CHIP_ER: begin
                                        // Command complete after the CMD byte.
                                        state <= S_CS_HOLD;
                                    end
                                    default: begin
                                        // Illegal opcode — still release CS
                                        // cleanly so the bus is left in a
                                        // known state.
                                        state <= S_CS_HOLD;
                                    end
                                endcase
                            end

                            PH_ADDR: begin
                                case (opcode)
                                    OP_PROGRAM: begin
                                        phase_id    <= PH_TX_DATA;
                                        phase_count <= 16'h0100;   // 256 bytes
                                        state       <= S_FETCH_REQ;
                                    end
                                    OP_READ: begin
                                        // Fetch rx_size from cmd_sram[4..5]
                                        // before starting RX_DATA.
                                        state <= S_SIZE_HI_REQ;
                                    end
                                    default: begin
                                        // OP_SECTOR_ER: complete after ADDR.
                                        state <= S_CS_HOLD;
                                    end
                                endcase
                            end

                            PH_TX_DATA,
                            PH_RX_DATA: begin
                                state <= S_CS_HOLD;
                            end

                            default: state <= S_CS_HOLD;
                        endcase
                    end
                end

                // ----------------------------------------------------------- SIZE_FETCH (0x03)
                S_SIZE_HI_REQ: begin
                    state <= S_SIZE_HI_LAT;
                end

                S_SIZE_HI_LAT: begin
                    rx_size_hi <= cmd_q;
                    state      <= S_SIZE_LO_REQ;
                end

                S_SIZE_LO_REQ: begin
                    state <= S_SIZE_LO_LAT;
                end

                S_SIZE_LO_LAT: begin
                    // Capture the low byte from cmd_q and check the combined
                    // value against zero before entering RX_DATA.
                    temp_eng_addr <= {temp_base[3:1], 9'h000};
                    phase_id      <= PH_RX_DATA;
                    byte_cnt      <= 16'h0000;
                    if ({rx_size_hi, cmd_q} == 16'h0000) begin
                        // Degenerate: zero bytes requested — skip to CS_HOLD.
                        phase_count <= 16'h0000;
                        state       <= S_CS_HOLD;
                    end else begin
                        phase_count <= {rx_size_hi, cmd_q};
                        state       <= S_FETCH_REQ;
                    end
                end

                // ----------------------------------------------------------- CS_HOLD / CS_DEASRT
                S_CS_HOLD: begin
                    if (sclk_tick) state <= S_CS_DEASRT;
                end

                S_CS_DEASRT: begin
                    if (sclk_tick) begin
                        state <= S_IDLE;
                        busy  <= 1'b0;
                    end
                end

                default: state <= S_IDLE;
            endcase
        end
    end

endmodule
