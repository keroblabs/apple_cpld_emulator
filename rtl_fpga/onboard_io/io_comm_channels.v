// -----------------------------------------------------------------------------
// io_comm_channels — Four bidirectional byte channels (0-3) between CPU and
// SPI master, with TX-full backpressure + sticky TX-overflow flag.
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md §11
// -----------------------------------------------------------------------------

module io_comm_channels (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        cpu_phi,

    input  wire        addr_comm_data,   // $C0x6
    input  wire        addr_comm_stat,   // $C0x7
    input  wire [1:0]  comm_ch_sel,
    input  wire        cpu_rw,
    input  wire [7:0]  cpu_din,

    input  wire        spi_frame_valid,
    input  wire [4:0]  spi_addr,
    /* verilator lint_off UNUSEDSIGNAL */
    input  wire [10:0] spi_data,
    /* verilator lint_on UNUSEDSIGNAL */

    output wire [7:0]  comm_data_dout,   // for CPU read of $C0x6
    output wire [7:0]  comm_stat_dout,   // for CPU read of $C0x7
    output wire [7:0]  comm_tx_data_ch0, // SPI readback at 0x07
    output wire [7:0]  comm_tx_data_ch1, // SPI readback at 0x09
    output wire [7:0]  comm_tx_data_ch2, // SPI readback at 0x0B
    output wire [7:0]  comm_tx_data_ch3, // SPI readback at 0x0D
    output wire [7:0]  comm_agg_status   // SPI default readback
);

reg [7:0] tx_data [0:3];
reg [7:0] rx_data [0:3];
reg [3:0] tx_pending;
reg [3:0] rx_full;
reg [3:0] tx_overflow;

assign comm_tx_data_ch0 = tx_data[0];
assign comm_tx_data_ch1 = tx_data[1];
assign comm_tx_data_ch2 = tx_data[2];
assign comm_tx_data_ch3 = tx_data[3];

assign comm_agg_status = {
    tx_pending[0], rx_full[0],
    tx_pending[1], rx_full[1],
    tx_pending[2], rx_full[2],
    tx_pending[3], rx_full[3]
};

assign comm_data_dout = rx_data[comm_ch_sel];
assign comm_stat_dout = {tx_pending[comm_ch_sel], rx_full[comm_ch_sel],
                         1'b0, tx_overflow[comm_ch_sel], 4'b0};

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        tx_data[0]  <= 8'b0; tx_data[1]  <= 8'b0; tx_data[2]  <= 8'b0; tx_data[3]  <= 8'b0;
        rx_data[0]  <= 8'b0; rx_data[1]  <= 8'b0; rx_data[2]  <= 8'b0; rx_data[3]  <= 8'b0;
        tx_pending  <= 4'b0;
        rx_full     <= 4'b0;
        tx_overflow <= 4'b0;
    end else begin
        // ---- TX path: SPI clear first, CPU set second (CPU wins) ----
        if (spi_frame_valid) begin
            case (spi_addr)
                5'h07: tx_pending[0] <= 1'b0;
                5'h09: tx_pending[1] <= 1'b0;
                5'h0B: tx_pending[2] <= 1'b0;
                5'h0D: tx_pending[3] <= 1'b0;
                default: ;
            endcase
        end

        // Backpressure: drop CPU writes when tx_pending == 1 (§11.4).
        if (cpu_phi && addr_comm_data && !cpu_rw) begin
            if (!tx_pending[comm_ch_sel]) begin
                tx_data[comm_ch_sel]    <= cpu_din;
                tx_pending[comm_ch_sel] <= 1'b1;
            end else begin
                tx_overflow[comm_ch_sel] <= 1'b1;
            end
        end

        // Any CPU read of $C0x7 clears tx_overflow for the selected channel.
        if (cpu_phi && addr_comm_stat && cpu_rw)
            tx_overflow[comm_ch_sel] <= 1'b0;

        // ---- RX path: CPU clear first, SPI set second (SPI wins) ----
        if (cpu_phi && addr_comm_data && cpu_rw)
            rx_full[comm_ch_sel] <= 1'b0;

        if (spi_frame_valid) begin
            case (spi_addr)
                5'h08: begin rx_data[0] <= spi_data[7:0]; rx_full[0] <= 1'b1; end
                5'h0A: begin rx_data[1] <= spi_data[7:0]; rx_full[1] <= 1'b1; end
                5'h0C: begin rx_data[2] <= spi_data[7:0]; rx_full[2] <= 1'b1; end
                5'h0E: begin rx_data[3] <= spi_data[7:0]; rx_full[3] <= 1'b1; end
                default: ;
            endcase
        end
    end
end

endmodule
