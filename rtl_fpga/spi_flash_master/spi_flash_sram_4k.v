// -----------------------------------------------------------------------------
// spi_flash_sram_4k — 4096 x 8 single-port read/write BRAM
//
// Bootrom-style interface (see rtl/bootrom.v) extended with a write port.
// Used as the temporary data scratchpad for spi_flash_master (program-page
// source, read-data destination).
//
// Design reference: docs/docs_design/spi_flash_master_design.md §6.2
// -----------------------------------------------------------------------------
module spi_flash_sram_4k (
    input  wire        clock,
    input  wire [11:0] address,
    input  wire        wren,
    input  wire        rden,
    input  wire [7:0]  d,
    output reg  [7:0]  q
);

    reg [7:0] mem [0:4095];

    integer i;
    initial begin
        for (i = 0; i < 4096; i = i + 1) mem[i] = 8'h00;
    end

    always @(posedge clock) begin
        if (wren) mem[address] <= d;
        if (rden) q             <= mem[address];
    end

endmodule
