// Exercise the same physical divider used by the Verilator coordinator.
module clock_block_tb;
    reg CLK_14M = 1'b0;
    wire PHI_0;
    wire PH3;
    integer edge_index;
    reg expected_phi0;
    reg expected_ph3;

    clock_block dut (.CLK_14M(CLK_14M), .PHI_0(PHI_0), .PH3(PH3));

    initial begin
        if ($test$plusargs("dump")) begin
            $dumpfile("cpu-clock.vcd");
            $dumpvars(0, clock_block_tb);
        end
        #1;
        if (PHI_0 !== 1'b0 || PH3 !== 1'b0)
            $fatal(1, "PHI_0 and PH3 must power up low");

        // Ten complete CPU periods; check both master-clock edges.
        for (edge_index = 1; edge_index <= 140; edge_index = edge_index + 1) begin
            CLK_14M = 1'b1;
            #1;
            expected_phi0 = ((edge_index / 7) % 2) != 0;
            expected_ph3 = (((edge_index - 1) / 7) % 2) != 0;
            if (PHI_0 !== expected_phi0)
                $fatal(1, "Wrong PHI_0 after rising edge %0d", edge_index);
            if (PH3 !== expected_ph3)
                $fatal(1, "PH3 is not one master period behind PHI_0 at edge %0d", edge_index);

            CLK_14M = 1'b0;
            #1;
            if (PHI_0 !== expected_phi0 || PH3 !== expected_ph3)
                $fatal(1, "PHI_0 changed on falling edge %0d", edge_index);
        end

        $display("PASS: /14 PHI_0, 7 master cycles per half-period, PH3 delays both edges by one period");
        $finish;
    end
endmodule
