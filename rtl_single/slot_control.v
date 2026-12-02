module slot_control (
    input          PHI_0,
    input          RESET,
    input          DMA_N,
    input          IOSEL_INT,
    input          CFFF_INT,
    input          SW_SLOTXROM,
    input          SW_SLOT3ROM,
    input   [2:0]  ADDR_10_8,

    output [2:0]   slot_index,
    output         internal_cxrom
);

reg [2:0] slot_index_r;

assign slot_index     = IOSEL_INT ? ADDR_10_8 : slot_index_r;
assign internal_cxrom = SW_SLOTXROM | (~SW_SLOT3ROM & (slot_index == 3'd3));

// Keep the current C8 mapping throughout CFFF, then retire it at the end
// of that granted cycle. Desktop cards maintain their own expansion latch.
always @(negedge PHI_0) begin
    if (~RESET)
        slot_index_r <= 3'd0;
    else if (DMA_N) begin
        if (IOSEL_INT)
            slot_index_r <= ADDR_10_8;
        else if (CFFF_INT)
            slot_index_r <= 3'd0;
    end
end

endmodule
