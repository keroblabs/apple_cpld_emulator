// -----------------------------------------------------------------------------
// io_audio_cass — Speaker ($C030) and cassette ($C020) toggle latches.
// Both toggle on ANY CPU access (read or write).
// -----------------------------------------------------------------------------

module io_audio_cass (
    input  wire clk,
    input  wire reset_n,
    input  wire cpu_phi,
    input  wire addr_cass,
    input  wire addr_spkr,
    output reg  speaker_out,
    output reg  cassette_out
);

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        speaker_out  <= 1'b0;
        cassette_out <= 1'b0;
    end else if (cpu_phi) begin
        if (addr_spkr) speaker_out  <= ~speaker_out;
        if (addr_cass) cassette_out <= ~cassette_out;
    end
end

endmodule
