module slot_control (
    input          CLK_14M,
    input          PHI_0,
    input          PH3,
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
reg       cfff_release_pending;
reg       phi0_sampled;

wire phi0_rise = PHI_0 && !phi0_sampled;

assign slot_index     = IOSEL_INT ? ADDR_10_8 : slot_index_r;
assign internal_cxrom = SW_SLOTXROM | (~SW_SLOT3ROM & (slot_index == 3'd3));

// Capture address-derived slot intent from the valid high-phase address.
// CFFF release is held until PH3 falls, after the post-PHI2 read sample. The
// pending bit is captured before the live CPU address may advance; the PH3
// tail never re-decodes that live address.
always @(posedge CLK_14M) begin
    phi0_sampled <= PHI_0;
    if (~RESET) begin
        slot_index_r <= 3'd0;
        cfff_release_pending <= 1'b0;
    end else if (!DMA_N) begin
        cfff_release_pending <= 1'b0;
    end else begin
        if (phi0_rise) begin
            if (IOSEL_INT) begin
                slot_index_r <= ADDR_10_8;
                cfff_release_pending <= 1'b0;
            end else if (CFFF_INT) begin
                cfff_release_pending <= 1'b1;
            end
        end

        // At this master edge PHI2 is low while PH3 is still high; the
        // read sample has passed and read ownership is about to end.
        if (!PHI_0 && PH3 && cfff_release_pending) begin
            slot_index_r <= 3'd0;
            cfff_release_pending <= 1'b0;
        end
    end
end

endmodule
