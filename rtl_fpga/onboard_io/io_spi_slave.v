// -----------------------------------------------------------------------------
// io_spi_slave — SPI-slave CDC + 16-bit shift register + frame latch + MISO.
//
// 16-bit MSB-first frame: { A[4:0], D[10:0] }.
// On CS rising edge the parent-supplied spi_readback is loaded into the
// outbound shift register; on CS falling edge a frame is latched iff
// exactly 16 SCK cycles were observed.
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md §4
// -----------------------------------------------------------------------------

module io_spi_slave (
    input  wire        clk,
    input  wire        reset_n,

    // SPI pads
    input  wire        spi_sck,
    input  wire        spi_mosi,
    input  wire        spi_cs_n,
    output reg         spi_miso,

    // Read-back to be shifted out on the NEXT frame
    input  wire [15:0] spi_readback,

    // Latched frame to consumers
    output reg         spi_frame_valid,
    output reg  [4:0]  spi_addr,
    output reg  [10:0] spi_data
);

reg [2:0] sck_sync;
reg [1:0] mosi_sync;
reg [1:0] cs_n_sync;

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        sck_sync  <= 3'b0;
        mosi_sync <= 2'b0;
        cs_n_sync <= 2'b11;
    end else begin
        sck_sync  <= {sck_sync[1:0], spi_sck};
        mosi_sync <= {mosi_sync[0], spi_mosi};
        cs_n_sync <= {cs_n_sync[0], spi_cs_n};
    end
end

wire sck_rise  = (sck_sync[2:1] == 2'b01);
wire sck_fall  = (sck_sync[2:1] == 2'b10);
wire cs_active = ~cs_n_sync[1];
wire mosi_s    = mosi_sync[1];

reg [15:0] shift_reg;
reg [4:0]  bit_cnt;
reg        cs_prev;
reg [15:0] tx_reg;

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        shift_reg       <= 16'b0;
        bit_cnt         <= 5'b0;
        cs_prev         <= 1'b1;
        spi_frame_valid <= 1'b0;
        spi_addr        <= 5'b0;
        spi_data        <= 11'b0;
        spi_miso        <= 1'b0;
        tx_reg          <= 16'b0;
    end else begin
        spi_frame_valid <= 1'b0;
        cs_prev         <= cs_active;

        if (!cs_active) begin
            bit_cnt   <= 5'b0;
            shift_reg <= 16'b0;
            if (cs_prev && (bit_cnt == 5'd16)) begin
                spi_frame_valid <= 1'b1;
                spi_addr        <= shift_reg[15:11];
                spi_data        <= shift_reg[10:0];
            end
        end else begin
            if (sck_rise) begin
                shift_reg <= {shift_reg[14:0], mosi_s};
                bit_cnt   <= bit_cnt + 5'd1;
            end
            if (sck_fall) begin
                spi_miso <= tx_reg[15];
                tx_reg   <= {tx_reg[14:0], 1'b0};
            end
            if (!cs_prev) tx_reg <= spi_readback;
        end
    end
end

endmodule
