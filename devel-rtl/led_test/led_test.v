module led_test (
    input wire CLK_50M,
    output wire LED1_N,
    output wire LED2_N
);
    reg [25:0] counter = 26'd0;
    always @(posedge CLK_50M)
        counter <= counter + 1'b1;
    assign LED1_N = ~counter[25];
    assign LED2_N = ~counter[24];
endmodule
