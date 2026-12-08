// MAX II CPU clock generator: 14.318180 MHz / 14 = 1.022727... MHz.
// Toggle every seven oscillator rising edges for a 50% duty cycle.
// Deliberately independent of CPU RESET and DMA: synchronous reset logic
// must continue to receive PHI_0 edges while the CPU is held in reset.
module clock_block(
    input           CLK_14M,
    output reg      PHI_0,
    output reg      PH3
);

reg [2:0] clock_count;

// MAX II supports power-up-low registers. Explicit initialization also
// makes the standalone RTL simulation deterministic.
initial begin
    clock_count = 3'd0;
    PHI_0 = 1'b0;
    PH3 = 1'b0;
end

always @(posedge CLK_14M) begin
    // Sample the undelayed phase on every master edge. This delays both
    // transitions by one complete CLK_14M period without a delay chain.
    PH3 <= PHI_0;

    if (clock_count == 3'd6) begin
        clock_count <= 3'd0;
        PHI_0 <= ~PHI_0;
    end else begin
        clock_count <= clock_count + 3'd1;
    end
end

endmodule
