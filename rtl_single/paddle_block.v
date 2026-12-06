module paddle_block(
    input           CLK_14M,
    input           PHI_0,
    input           RESET,

    input           PDL_STROBE_n,

    input [7:0]     PDL_VALUE_0,
    input [7:0]     PDL_VALUE_1,
    input [7:0]     PDL_VALUE_2,
    input [7:0]     PDL_VALUE_3,

    output reg      PDL0,
    output reg      PDL1,
    output reg      PDL2,
    output reg      PDL3
);

localparam PADDLE_STATE_IDLE    = 2'b00;
localparam PADDLE_STATE_CHARGE  = 2'b01;
localparam PADDLE_STATE_RELEASE = 2'b10;

// The former divider advanced once per PHI_0 rising edge and counted
// 0..12: thirteen CPU periods. PHI_0 spans fourteen CLK_14M rising edges,
// so one paddle count step is exactly 13 * 14 = 182 oscillator rises.
localparam [7:0] PADDLE_DIVIDER_TERMINAL = 8'd181;

reg [7:0] paddle_count;
reg [7:0] paddle_divider;
reg [1:0] paddle_state;
reg       phi0_sampled;

reg [7:0] paddle_value_0;
reg [7:0] paddle_value_1;
reg [7:0] paddle_value_2;
reg [7:0] paddle_value_3;

wire phi0_rise = PHI_0 && !phi0_sampled;

// All state is clocked by the board oscillator. PHI_0 is a related-clock
// phase enable used only to qualify the Apple paddle trigger and comparator;
// it is never used as a functional clock in this block.
always @(posedge CLK_14M) begin
    if (!RESET) begin
        paddle_state <= PADDLE_STATE_IDLE;
        paddle_count <= 8'd0;
        paddle_divider <= 8'd0;
        phi0_sampled <= PHI_0;
        PDL0 <= 1'b0;
        PDL1 <= 1'b0;
        PDL2 <= 1'b0;
        PDL3 <= 1'b0;
        paddle_value_0 <= 8'd128;
        paddle_value_1 <= 8'd200;
        paddle_value_2 <= 8'd70;
        paddle_value_3 <= 8'd90;
    end else begin
        phi0_sampled <= PHI_0;

        case (paddle_state)
            PADDLE_STATE_IDLE: begin
                // PDL_STROBE_n is qualified by RESET/DMA_N in io_common.
                // Waiting for the generated CPU rising phase makes a wide
                // C070/C073 strobe one transaction and gives address/data
                // setup before the trigger is accepted.
                if (phi0_rise && !PDL_STROBE_n) begin
                    paddle_state <= PADDLE_STATE_CHARGE;
                    paddle_count <= 8'd0;
                    paddle_divider <= 8'd0;
                    PDL0 <= 1'b1;
                    PDL1 <= 1'b1;
                    PDL2 <= 1'b1;
                    PDL3 <= 1'b1;
                    paddle_value_0 <= PDL_VALUE_0;
                    paddle_value_1 <= PDL_VALUE_1;
                    paddle_value_2 <= PDL_VALUE_2;
                    paddle_value_3 <= PDL_VALUE_3;
                end
            end

            PADDLE_STATE_CHARGE: begin
                if (phi0_rise) begin
                    if (paddle_count == paddle_value_0) PDL0 <= 1'b0;
                    if (paddle_count == paddle_value_1) PDL1 <= 1'b0;
                    if (paddle_count == paddle_value_2) PDL2 <= 1'b0;
                    if (paddle_count == paddle_value_3) PDL3 <= 1'b0;

                    if (paddle_count == 8'hFF)
                        paddle_state <= PADDLE_STATE_RELEASE;
                end

                if (paddle_divider == PADDLE_DIVIDER_TERMINAL) begin
                    paddle_count <= paddle_count + 8'd1;
                    paddle_divider <= 8'd0;
                end else begin
                    paddle_divider <= paddle_divider + 8'd1;
                end
            end

            PADDLE_STATE_RELEASE: begin
                // Do not retrigger while the qualified Apple strobe remains
                // active. A new access is accepted only on a later PHI_0 rise.
                if (PDL_STROBE_n)
                    paddle_state <= PADDLE_STATE_IDLE;
            end

            default: begin
                paddle_state <= PADDLE_STATE_IDLE;
            end
        endcase
    end
end

endmodule
