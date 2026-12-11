// -----------------------------------------------------------------------------
// onboard_io — Onboard I/O top-level (Phases B/C of the partitioning plan).
//
// Pure structural wrapper over the sub-modules in rtl/onboard_io/:
//   io_addr_decode   — combinational $C0xx sub-region decode
//   io_spi_slave     — 16-bit SPI slave (CDC + shift + MISO)
//   io_keyboard      — kbd_data / kbd_strobe
//   io_paddles       — 4 x 11-bit paddle counter (any-access trigger at $C070)
//   io_buttons       — button override + $C060-$C067 input MUX
//   io_audio_cass    — speaker / cassette toggle
//   io_comm_channels — 4 x bidirectional channel with TX backpressure
//   io_disk_ii       — Disk II slot-6 controller (slot $C0E0-$C0EF)
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md (§15)
// Architecture reference (disk): docs/docs_architecture/apple2-disk-ii-reference.md
// -----------------------------------------------------------------------------

module onboard_io (
    input  wire        clk,
    input  wire        reset_n,

    // CPU Bus
    input  wire [7:0]  cpu_addr,
    input  wire [7:0]  cpu_din,
    output reg  [7:0]  cpu_dout,
    input  wire        cpu_rw,
    input  wire        cpu_phi,

    input  wire        cs_onboard_io,
    output wire        onboard_bus_cs,

    // SPI slave
    input  wire        spi_sck,
    input  wire        spi_mosi,
    output wire        spi_miso,
    input  wire        spi_cs_n,

    // Audio / cassette
    output wire        speaker_out,
    output wire        cassette_out,
    input  wire        cassette_in,

    // Buttons
    input  wire        btn0,
    input  wire        btn1,
    input  wire        btn2
);

//////////////////////////////////////////////////////////////////////////////////////
// Address decode
//////////////////////////////////////////////////////////////////////////////////////

wire        addr_kbd_data, addr_kbd_clr, addr_kbd_strb;
wire        addr_cass, addr_spkr, addr_input, addr_pdl_trig;
wire        addr_comm_data, addr_comm_stat;
wire [1:0]  comm_ch_sel;

io_addr_decode u_addr (
    .cpu_addr      (cpu_addr),
    .cs_onboard_io (cs_onboard_io),
    .addr_kbd_data (addr_kbd_data),
    .addr_kbd_clr  (addr_kbd_clr),
    .addr_kbd_strb (addr_kbd_strb),
    .addr_cass     (addr_cass),
    .addr_spkr     (addr_spkr),
    .addr_input    (addr_input),
    .addr_pdl_trig (addr_pdl_trig),
    .addr_comm_data(addr_comm_data),
    .addr_comm_stat(addr_comm_stat),
    .comm_ch_sel   (comm_ch_sel)
);

//////////////////////////////////////////////////////////////////////////////////////
// SPI slave + readback mux
//////////////////////////////////////////////////////////////////////////////////////

wire        spi_frame_valid;
wire [4:0]  spi_addr;
wire [10:0] spi_data;

wire [7:0]  kbd_data;
wire        kbd_strobe;
wire [3:0]  pdl_active;
wire [7:0]  input_mux_dout;
wire [7:0]  comm_data_dout, comm_stat_dout;
wire [7:0]  comm_tx_data_ch0, comm_tx_data_ch1, comm_tx_data_ch2, comm_tx_data_ch3;
wire [7:0]  comm_agg_status;
wire        disk_bus_cs;
wire [7:0]  disk_cpu_dout;
wire [10:0] disk_status;
wire [7:0]  disk_tx_data;

// Read-back to be shifted out on the NEXT SPI frame (registered inside io_spi_slave).
reg [15:0] spi_readback;
always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        spi_readback <= 16'b0;
    end else if (spi_frame_valid) begin
        case (spi_addr)
            5'h07:   spi_readback <= {8'b0, comm_tx_data_ch0};
            5'h09:   spi_readback <= {8'b0, comm_tx_data_ch1};
            5'h0B:   spi_readback <= {8'b0, comm_tx_data_ch2};
            5'h0D:   spi_readback <= {8'b0, comm_tx_data_ch3};
            5'h10:   spi_readback <= {5'b0, disk_status};
            5'h11:   spi_readback <= {8'b0, disk_tx_data};
            default: spi_readback <= {5'b0, kbd_strobe, 2'b0, comm_agg_status};
        endcase
    end
end

io_spi_slave u_spi (
    .clk             (clk),
    .reset_n         (reset_n),
    .spi_sck         (spi_sck),
    .spi_mosi        (spi_mosi),
    .spi_cs_n        (spi_cs_n),
    .spi_miso        (spi_miso),
    .spi_readback    (spi_readback),
    .spi_frame_valid (spi_frame_valid),
    .spi_addr        (spi_addr),
    .spi_data        (spi_data)
);

//////////////////////////////////////////////////////////////////////////////////////
// Feature sub-modules
//////////////////////////////////////////////////////////////////////////////////////

wire [6:0] kbd_data_7;
assign kbd_data = {kbd_strobe, kbd_data_7};

io_keyboard u_kbd (
    .clk             (clk),
    .reset_n         (reset_n),
    .cpu_phi         (cpu_phi),
    .cpu_rw          (cpu_rw),
    .addr_kbd_clr    (addr_kbd_clr),
    .spi_frame_valid (spi_frame_valid),
    .spi_addr        (spi_addr),
    .spi_data        (spi_data),
    .kbd_data        (kbd_data_7),
    .kbd_strobe      (kbd_strobe)
);

io_paddles u_pdl (
    .clk             (clk),
    .reset_n         (reset_n),
    .cpu_phi         (cpu_phi),
    .addr_pdl_trig   (addr_pdl_trig),
    .spi_frame_valid (spi_frame_valid),
    .spi_addr        (spi_addr),
    .spi_data        (spi_data),
    .pdl_active      (pdl_active)
);

io_buttons u_btn (
    .clk             (clk),
    .reset_n         (reset_n),
    .spi_frame_valid (spi_frame_valid),
    .spi_addr        (spi_addr),
    .spi_data        (spi_data),
    .btn0            (btn0),
    .btn1            (btn1),
    .btn2            (btn2),
    .cassette_in     (cassette_in),
    .pdl_active      (pdl_active),
    .cpu_addr_lo3    (cpu_addr[2:0]),
    .input_mux_dout  (input_mux_dout)
);

io_audio_cass u_ac (
    .clk          (clk),
    .reset_n      (reset_n),
    .cpu_phi      (cpu_phi),
    .addr_cass    (addr_cass),
    .addr_spkr    (addr_spkr),
    .speaker_out  (speaker_out),
    .cassette_out (cassette_out)
);

io_comm_channels u_comm (
    .clk              (clk),
    .reset_n          (reset_n),
    .cpu_phi          (cpu_phi),
    .addr_comm_data   (addr_comm_data),
    .addr_comm_stat   (addr_comm_stat),
    .comm_ch_sel      (comm_ch_sel),
    .cpu_rw           (cpu_rw),
    .cpu_din          (cpu_din),
    .spi_frame_valid  (spi_frame_valid),
    .spi_addr         (spi_addr),
    .spi_data         (spi_data),
    .comm_data_dout   (comm_data_dout),
    .comm_stat_dout   (comm_stat_dout),
    .comm_tx_data_ch0 (comm_tx_data_ch0),
    .comm_tx_data_ch1 (comm_tx_data_ch1),
    .comm_tx_data_ch2 (comm_tx_data_ch2),
    .comm_tx_data_ch3 (comm_tx_data_ch3),
    .comm_agg_status  (comm_agg_status)
);

io_disk_ii u_disk (
    .clk             (clk),
    .reset_n         (reset_n),
    .cpu_addr        (cpu_addr),
    .cpu_din         (cpu_din),
    .cpu_dout        (disk_cpu_dout),
    .cpu_rw          (cpu_rw),
    .cpu_phi         (cpu_phi),
    .cs_onboard_io   (cs_onboard_io),
    .disk_bus_cs     (disk_bus_cs),
    .spi_frame_valid (spi_frame_valid),
    .spi_addr        (spi_addr),
    .spi_data        (spi_data),
    .disk_status     (disk_status),
    .disk_tx_data    (disk_tx_data)
);

//////////////////////////////////////////////////////////////////////////////////////
// Bus-cs aggregator + CPU read MUX
//////////////////////////////////////////////////////////////////////////////////////

assign onboard_bus_cs = addr_kbd_data || addr_kbd_strb
                     || addr_cass     || addr_spkr
                     || addr_input    || addr_pdl_trig
                     || addr_comm_data|| addr_comm_stat
                     || disk_bus_cs;

always @(*) begin
    cpu_dout = 8'h00;
    if (cs_onboard_io) begin
        if      (addr_kbd_data && cpu_rw) cpu_dout = kbd_data;
        else if (addr_kbd_strb && cpu_rw) cpu_dout = {kbd_strobe, 7'b0};
        else if (addr_input    && cpu_rw) cpu_dout = input_mux_dout;
        else if (addr_comm_data&& cpu_rw) cpu_dout = comm_data_dout;
        else if (addr_comm_stat&& cpu_rw) cpu_dout = comm_stat_dout;
        else if (disk_bus_cs)             cpu_dout = disk_cpu_dout;
    end
end

endmodule
