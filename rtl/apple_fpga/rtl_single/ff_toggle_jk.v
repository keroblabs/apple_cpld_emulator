module ff_toggle_jk (
    input       CLK,
    input       RESET,
    input       SET_n,
    input       CLEAR_n,
    output      Q
);

assign Q = state;

reg         state;

always @(posedge CLK) begin
    if (!RESET) begin
        state       <= 1'b0;
    end else begin
        if (~state && ~SET_n && CLEAR_n) begin
            state   <= 1'b1;
        end else if (state && SET_n && ~CLEAR_n) begin
            state   <= 1'b0;
        end
    end
end 

endmodule
