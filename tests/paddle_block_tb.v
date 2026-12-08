`timescale 1ns/1ps

module paddle_block_tb;
    reg CLK_14M = 1'b0;
    wire PHI_0;
    wire PH3;
    reg RESET = 1'b0;
    reg PDL_STROBE_n = 1'b1;
    reg [7:0] PDL_VALUE_0 = 8'd128;
    reg [7:0] PDL_VALUE_1 = 8'd200;
    reg [7:0] PDL_VALUE_2 = 8'd70;
    reg [7:0] PDL_VALUE_3 = 8'd90;
    wire PDL0, PDL1, PDL2, PDL3;
    integer checks = 0;

    always #5 CLK_14M = ~CLK_14M;
    clock_block u_clock_block (.CLK_14M(CLK_14M), .PHI_0(PHI_0), .PH3(PH3));
    paddle_block dut (
        .CLK_14M(CLK_14M), .PHI_0(PHI_0), .RESET(RESET),
        .PDL_STROBE_n(PDL_STROBE_n),
        .PDL_VALUE_0(PDL_VALUE_0), .PDL_VALUE_1(PDL_VALUE_1),
        .PDL_VALUE_2(PDL_VALUE_2), .PDL_VALUE_3(PDL_VALUE_3),
        .PDL0(PDL0), .PDL1(PDL1), .PDL2(PDL2), .PDL3(PDL3)
    );

    task automatic wait_cycles(input integer count);
        integer n;
        begin
            for (n = 0; n < count; n = n + 1) begin
                @(posedge CLK_14M);
                #1;
            end
        end
    endtask

    task automatic check(input bit condition, input string message);
        begin
            checks = checks + 1;
            if (!condition)
                $fatal(1, "FAIL: %0s", message);
        end
    endtask

    task automatic trigger(input integer leave_strobe_active);
        begin
            PDL_STROBE_n = 1'b0;
            @(posedge PHI_0);
            @(posedge CLK_14M);
            #1;
            check(PDL0 && PDL1 && PDL2 && PDL3, "accepted trigger asserts all paddles");
            if (leave_strobe_active == 0)
                PDL_STROBE_n = 1'b1;
        end
    endtask

    task automatic measure_equal(input [7:0] value);
        integer width;
        integer expected;
        begin
            PDL_VALUE_0 = value;
            PDL_VALUE_1 = value;
            PDL_VALUE_2 = value;
            PDL_VALUE_3 = value;
            trigger(0);
            expected = (13 * value + 1) * 14;
            width = 0;
            while (PDL0 || PDL1 || PDL2 || PDL3) begin
                check((PDL0 === PDL1) && (PDL0 === PDL2) && (PDL0 === PDL3),
                      "equal snapshots deassert together");
                width = width + 1;
                @(posedge CLK_14M);
                #1;
            end
            checks = checks + 1;
            if (width != expected)
                $fatal(1, "FAIL: paddle value %0d width %0d CLK_14M rises, expected %0d",
                       value, width, expected);
            // The legacy block remains busy until the shared 8-bit counter
            // wraps at 255, even after a channel output has fallen.
            wait_cycles(50000);
        end
    endtask

    integer w0, w1, w2, w3;
    integer expected0, expected1, expected2, expected3;
    integer n;

    initial begin
        wait_cycles(32);
        RESET = 1'b1;
        wait_cycles(20);

        // The reset-fed controller values are captured at the actual trigger.
        trigger(0);
        w0 = 0; w1 = 0; w2 = 0; w3 = 0;
        while (PDL0 || PDL1 || PDL2 || PDL3) begin
            if (PDL0) w0 = w0 + 1;
            if (PDL1) w1 = w1 + 1;
            if (PDL2) w2 = w2 + 1;
            if (PDL3) w3 = w3 + 1;
            @(posedge CLK_14M);
            #1;
        end
        expected0 = (13 * 128 + 1) * 14;
        expected1 = (13 * 200 + 1) * 14;
        expected2 = (13 * 70 + 1) * 14;
        expected3 = (13 * 90 + 1) * 14;
        checks = checks + 1;
        if (w0 != expected0 || w1 != expected1 || w2 != expected2 || w3 != expected3)
            $fatal(1, "FAIL: default widths %0d/%0d/%0d/%0d expected %0d/%0d/%0d/%0d",
                   w0, w1, w2, w3, expected0, expected1, expected2, expected3);
        wait_cycles(50000);

        measure_equal(8'd0);
        measure_equal(8'd1);
        measure_equal(8'd70);
        measure_equal(8'd90);
        measure_equal(8'd128);
        measure_equal(8'd200);
        measure_equal(8'd254);
        measure_equal(8'd255);

        // Live SPI-side input changes during a measurement must not alter its
        // captured threshold. The next accepted trigger takes the new value.
        PDL_VALUE_0 = 8'd70;
        PDL_VALUE_1 = 8'd70;
        PDL_VALUE_2 = 8'd70;
        PDL_VALUE_3 = 8'd70;
        trigger(0);
        wait_cycles(5000);
        PDL_VALUE_0 = 8'd0;
        PDL_VALUE_1 = 8'd0;
        PDL_VALUE_2 = 8'd0;
        PDL_VALUE_3 = 8'd0;
        check(PDL0 && PDL1 && PDL2 && PDL3,
              "mid-measurement value update cannot shorten active snapshot");
        n = 0;
        while (PDL0 || PDL1 || PDL2 || PDL3) begin
            n = n + 1;
            @(posedge CLK_14M);
            #1;
        end
        checks = checks + 1;
        if (n + 5000 != (13 * 70 + 1) * 14)
            $fatal(1, "FAIL: snapshotted value 70 width %0d + 5000", n);
        wait_cycles(50000);
        measure_equal(8'd0);

        // Keeping the strobe low through completion and release must not
        // start repeated measurements. It is released explicitly afterward.
        PDL_VALUE_0 = 8'd0;
        PDL_VALUE_1 = 8'd0;
        PDL_VALUE_2 = 8'd0;
        PDL_VALUE_3 = 8'd0;
        trigger(1);
        while (PDL0 || PDL1 || PDL2 || PDL3) begin
            @(posedge CLK_14M);
            #1;
        end
        wait_cycles(50000);
        check(!PDL0 && !PDL1 && !PDL2 && !PDL3,
              "held trigger does not create a second measurement");
        PDL_STROBE_n = 1'b1;
        wait_cycles(3);
        check(!PDL0 && !PDL1 && !PDL2 && !PDL3,
              "release does not assert paddles without a new qualified phase");

        $display("PASS: %0d paddle timing/snapshot checks", checks);
        $finish;
    end

    initial begin
        #10000000;
        $fatal(1, "FAIL: paddle_block_tb timeout");
    end
endmodule
