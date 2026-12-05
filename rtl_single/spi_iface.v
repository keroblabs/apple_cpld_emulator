module spi_iface (
    input           reset,
    input           phi0,
    
    input           spi_cs,
    input           spi_clk,
    input           spi_mosi,
    output          spi_miso,

    input  [7:0]    reg_wr_data,

    output [7:0]    reg_rd_data,
    output [6:0]    reg_kbd_data,

    output [7:0]    reg_paddle_0,
    output [7:0]    reg_paddle_1,
    output [7:0]    reg_paddle_2,
    output [7:0]    reg_paddle_3,
    output reg      reg_sw0,
    output reg      reg_sw1,
    output reg      reg_sw2,

    input           reg_wr_pending_set,
    input           reg_rd_pending_clr,
    input           reg_kbd_pending_clr,

    output          reg_wr_pending_state,
    output          reg_rd_pending_state,
    output          reg_kbd_pending_state

);

assign spi_miso    = tx_shifter_r[7];
assign reg_rd_data = reg_rd_data_int;
assign reg_kbd_data = reg_kbd_data_int;
assign reg_paddle_0 = reg_paddle_0_int;
assign reg_paddle_1 = reg_paddle_1_int;
assign reg_paddle_2 = reg_paddle_2_int;
assign reg_paddle_3 = reg_paddle_3_int;

// Each domain uses only its own toggle and the second synchronizer stage.
assign reg_wr_pending_state  = reg_wr_pending_int_sync[1] ^ reg_wr_pending_ext;
assign reg_rd_pending_state  = reg_rd_pending_int_sync[1] ^ reg_rd_pending_ext;
assign reg_kbd_pending_state = reg_kbd_pending_int_sync[1] ^ reg_kbd_pending_ext;

wire spi_wr_pending  = reg_wr_pending_int ^ reg_wr_pending_ext_sync[1];
wire spi_rd_pending  = reg_rd_pending_int ^ reg_rd_pending_ext_sync[1];
wire spi_kbd_pending = reg_kbd_pending_int ^ reg_kbd_pending_ext_sync[1];

reg [7:0]  reg_rd_data_int;
reg [6:0]  reg_kbd_data_int;
reg [7:0]  reg_paddle_0_int;
reg [7:0]  reg_paddle_1_int;
reg [7:0]  reg_paddle_2_int;
reg [7:0]  reg_paddle_3_int;

reg [3:0]  bit_count_r, bit_count_x;
reg [7:0]  tx_shifter_r, tx_shifter_x;
reg [12:0] rx_shifter_r, rx_shifter_x;

reg        reg_wr_pending_ext, reg_wr_pending_int;
reg        reg_rd_pending_ext, reg_rd_pending_int;
reg        reg_kbd_pending_ext, reg_kbd_pending_int;

// Keep request visibility stable throughout the CPU high phase, including
// the rising-edge read capture and falling-edge acknowledgement.
// First-stage synchronizers must not feed functional logic.
(* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
reg [1:0] reg_wr_pending_int_sync, reg_rd_pending_int_sync, reg_kbd_pending_int_sync;
(* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
reg [1:0] reg_wr_pending_ext_sync, reg_rd_pending_ext_sync, reg_kbd_pending_ext_sync;

// SPI can be stopped during reset. Assert asynchronously, release locally
// after two SCLK edges. The master supplies five CS-high clocks before a frame:
// two for reset release, two for crossing state, one to load status.
(* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
reg [1:0] spi_reset_sync;
wire spi_reset_n = spi_reset_sync[1];
reg tx_read_valid;

always @(posedge spi_clk or negedge reset) begin
    if (!reset)
        spi_reset_sync <= 2'b00;
    else
        spi_reset_sync <= {spi_reset_sync[0], 1'b1};
end

always @(negedge phi0) begin
    if (!reset) begin
        reg_wr_pending_int_sync  <= 2'b00;
        reg_rd_pending_int_sync  <= 2'b00;
        reg_kbd_pending_int_sync <= 2'b00;
    end else begin
        reg_wr_pending_int_sync  <= {reg_wr_pending_int_sync[0], reg_wr_pending_int};
        reg_rd_pending_int_sync  <= {reg_rd_pending_int_sync[0], reg_rd_pending_int};
        reg_kbd_pending_int_sync <= {reg_kbd_pending_int_sync[0], reg_kbd_pending_int};
    end
end

always @(posedge spi_clk or negedge spi_reset_n) begin
    if (!spi_reset_n) begin
        reg_wr_pending_ext_sync  <= 2'b00;
        reg_rd_pending_ext_sync  <= 2'b00;
        reg_kbd_pending_ext_sync <= 2'b00;
    end else begin
        reg_wr_pending_ext_sync  <= {reg_wr_pending_ext_sync[0], reg_wr_pending_ext};
        reg_rd_pending_ext_sync  <= {reg_rd_pending_ext_sync[0], reg_rd_pending_ext};
        reg_kbd_pending_ext_sync <= {reg_kbd_pending_ext_sync[0], reg_kbd_pending_ext};
    end
end

always @(negedge phi0) begin
    if (!reset) begin
        reg_wr_pending_ext  <= 1'b0;
        reg_rd_pending_ext <= 1'b0;
        reg_kbd_pending_ext <= 1'b0;
    end else begin
        if (~reg_wr_pending_set && ~reg_wr_pending_state)  reg_wr_pending_ext  <= ~reg_wr_pending_ext;
        if (~reg_rd_pending_clr && reg_rd_pending_state)   reg_rd_pending_ext  <= ~reg_rd_pending_ext;
        if (~reg_kbd_pending_clr && reg_kbd_pending_state) reg_kbd_pending_ext <= ~reg_kbd_pending_ext;
    end
end

always @(*) begin
    bit_count_x = bit_count_r;
    tx_shifter_x = tx_shifter_r;
    rx_shifter_x = rx_shifter_r;

    // Accept thirteen payload/frame edges and the legacy trailing edge.
    // Saturating at fourteen prevents extra SCK edges from wrapping the
    // four-bit counter and replaying a command while CS remains asserted.
    if (~spi_cs && (bit_count_r < 4'd14)) begin
        rx_shifter_x = {rx_shifter_r[11:0], spi_mosi};
        tx_shifter_x = {tx_shifter_r[6:0], 1'b0};
        bit_count_x = bit_count_r + 1'b1;

        // Five selector bits arrive before the payload. Only selector zero
        // returns the Apple->controller mailbox byte when pending.
        if (bit_count_x == 4'd5) begin
            if ((rx_shifter_x[4:0] == 5'd0) && tx_shifter_r[7] && spi_wr_pending)
                tx_shifter_x = reg_wr_data;
            else
                tx_shifter_x = 8'hFF;
        end
    end
end

always @(posedge spi_clk or negedge spi_reset_n) begin
    if (!spi_reset_n) begin
        bit_count_r <= 4'd0;
        rx_shifter_r <= 13'd0;
        tx_shifter_r <= 8'd0;
        tx_read_valid <= 1'b0;
        reg_rd_data_int <= 8'd0;
        reg_kbd_data_int <= 7'd0;
        reg_paddle_0_int <= 8'd128;
        reg_paddle_1_int <= 8'd200;
        reg_paddle_2_int <= 8'd70;
        reg_paddle_3_int <= 8'd90;
        reg_sw0 <= 1'b0;
        reg_sw1 <= 1'b0;
        reg_sw2 <= 1'b0;

        reg_wr_pending_int  <= 1'b0;
        reg_rd_pending_int  <= 1'b0;
        reg_kbd_pending_int <= 1'b0;
    end else begin
        if (spi_cs) begin
            bit_count_r <= 4'd0;
            rx_shifter_r <= 13'd0;
            tx_shifter_r <= {2'b00, spi_kbd_pending, spi_rd_pending,
                            spi_wr_pending, 3'b000};
            tx_read_valid <= 1'b0;
        end else if (bit_count_r < 4'd14) begin
            bit_count_r <= bit_count_x;
            rx_shifter_r <= rx_shifter_x;
            tx_shifter_r <= tx_shifter_x;

            // A selector-0 acknowledgement must refer to the byte loaded
            // at edge five, not to a request arriving later in this frame.
            if (bit_count_x == 4'd5)
                // At edge five the current MISO bit is the advertised WR
                // pending status. Never consume a byte not advertised.
                tx_read_valid <= (rx_shifter_x[4:0] == 5'd0) &&
                                 tx_shifter_r[7] && spi_wr_pending;

            if (bit_count_x == 4'd13) begin
                case (rx_shifter_x[12:8])
                    5'd0: begin 
                        if (tx_read_valid && spi_wr_pending) begin
                            reg_wr_pending_int  <= ~reg_wr_pending_int;
                        end
                    end
                    5'd1: begin 
                        if (~spi_rd_pending) begin 
                            reg_rd_pending_int  <= ~reg_rd_pending_int;
                            reg_rd_data_int     <= rx_shifter_x[7:0]; 
                        end
                    end
                    5'd2: begin 
                        if (~spi_kbd_pending) begin
                            reg_kbd_pending_int <= ~reg_kbd_pending_int;
                            reg_kbd_data_int    <= rx_shifter_x[6:0]; 
                        end
                    end
                    5'd3: begin reg_paddle_0_int <= rx_shifter_x[7:0]; end
                    5'd4: begin reg_paddle_1_int <= rx_shifter_x[7:0]; end
                    // Selector 5 is reserved for SPI_REGISTER_NONE status polls.
                    5'd6: reg_paddle_2_int <= rx_shifter_x[7:0];
                    5'd7: reg_paddle_3_int <= rx_shifter_x[7:0];
                    5'd8: begin
                        reg_sw0 <= rx_shifter_x[0];
                        reg_sw1 <= rx_shifter_x[1];
                        reg_sw2 <= rx_shifter_x[2];
                        end
                    default: begin
                    end
                endcase
            end
        end
    end
end

endmodule
