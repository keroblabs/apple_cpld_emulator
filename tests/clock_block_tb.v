// Exercise the same physical divider used by the Verilator coordinator.
module clock_block_tb;
    reg CLK_14M = 1'b0;
    wire PHI_0;
    integer edge_index;
    reg expected;

    clock_block dut (.CLK_14M(CLK_14M), .PHI_0(PHI_0));

    initial begin
        #1;
        if (PHI_0 !== 1'b0)
            $fatal(1, "PHI_0 must power up low");

        // Ten complete CPU periods; check both master-clock edges.
        for (edge_index = 1; edge_index <= 140; edge_index = edge_index + 1) begin
            CLK_14M = 1'b1;
            #1;
            expected = ((edge_index / 7) % 2) != 0;
            if (PHI_0 !== expected)
                $fatal(1, "Wrong PHI_0 after rising edge %0d", edge_index);

            CLK_14M = 1'b0;
            #1;
            if (PHI_0 !== expected)
                $fatal(1, "PHI_0 changed on falling edge %0d", edge_index);
        end

        $display("PASS: /14 clock, 7 master cycles per half-period, startup low");
        $finish;
    end
endmodule
