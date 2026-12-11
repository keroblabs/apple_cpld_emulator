// -----------------------------------------------------------------------------
// bootrom
//
// 256 B synchronous-read on-chip ROM (BRAM), described in
// apple2_memory_design.md §18.
//
// Initialised at elaboration from `bootrom.hex` via $readmemh.  A single
// BRAM18 (or equivalent) is inferred; there is no write port.
// -----------------------------------------------------------------------------
module bootrom (
    input  wire        clock,
    input  wire [7:0]  address,
    input  wire        rden,
    output reg  [7:0]  q
);

    reg [7:0] rom_buffer [0:255];

    initial begin
        $readmemh("bootrom.hex", rom_buffer);
    end

    always @(posedge clock) begin
        if (rden) begin
            q <= rom_buffer[address];
        end
    end

endmodule
