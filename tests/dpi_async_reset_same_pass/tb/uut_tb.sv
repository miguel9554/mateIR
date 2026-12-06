// Regression for the DPI wrapper: an async reset edge landing in the SAME scheduler
// pass as a clock edge must dominate the clock commit even when q already equals
// the reset value. This TB intentionally drives clk and rst in the same timestep.
// The checker samples pre-NBA at each posedge clk, so each phase is checked by the
// NEXT edge; phases deliberately do not reset q in between.
// Every checked outcome is deterministic in RTL:
//   A: `clk = 1; rst = 1;` in one statement -> q = 0 (rst is 1 when the block runs).
//   B: blocking rst = 1 inside @(posedge clk) -> q = d may be sampled first, but the
//      rst posedge retriggers the block and the final value is 0.
//   D: mid-cycle async resets (qn has no reset; comb_o mixes both flops and d).
//   C: reset RELEASED at a clock edge with a non-blocking drive (rst <= 0): the
//      block samples rst == 1 in the Active region -> q = 0 at that edge, then a
//      later edge loads d. (A blocking release here would be an RTL race and is
//      deliberately not tested.)
module uut_tb(
    uut_if.master _if
);
    logic arm_b = 1'b0;
    logic arm_c = 1'b0;

    always @(posedge _if.clk) begin
        if (arm_b) _if.rst = 1'b1;
        if (arm_c) _if.rst <= 1'b0;
    end

    initial begin
        _if.clk = 1'b0;
        _if.rst = 1'b1;
        _if.d   = 8'h5a;
        #2ns _if.rst = 1'b0;
        #3ns _if.clk = 1'b1;           // t=5: q = 5a
        #5ns _if.clk = 1'b0;
        // A: q -> 0 by a plain async reset, then clk and rst rise together.
        #2ns _if.rst = 1'b1;           // t=12
        #2ns _if.rst = 1'b0;           // t=14
        #1ns begin _if.clk = 1'b1; _if.rst = 1'b1; end  // t=15
        #2ns _if.rst = 1'b0;
        #3ns _if.clk = 1'b0;           // t=20
        // Sampling edge: sampled pre-NBA, so it checks A's result (q == 0). rst is low
        // here, so q then loads d.
        #5ns _if.clk = 1'b1;           // t=25
        #5ns _if.clk = 1'b0;           // t=30
        // Plain async reset pulse (clk low) so q == 0 again, independent of A's outcome.
        #2ns _if.rst = 1'b1;           // t=32
        #1ns _if.rst = 1'b0;           // t=33
        // B: q == 0, d != 0, then rst rises inside the clk process at the edge.
        #1ns _if.d = 8'h3c;            // t=34
        #1ns begin arm_b = 1'b1; _if.clk = 1'b1; end   // t=35
        #2ns begin arm_b = 1'b0; _if.rst = 1'b0; end
        #3ns _if.clk = 1'b0;           // t=40
        // Sampling edge: checks B's result (q == 0); rst is low, so q loads d.
        #5ns _if.clk = 1'b1;           // t=45
        #5ns _if.clk = 1'b0;           // t=50
        // C: hold reset, release it (non-blocking) at a clock edge.
        #2ns _if.rst = 1'b1;           // t=52
        #3ns begin arm_c = 1'b1; _if.clk = 1'b1; end   // t=55
        #2ns arm_c = 1'b0;
        #3ns _if.clk = 1'b0;           // t=60
        #5ns begin _if.d = 8'h77; _if.clk = 1'b1; end  // t=65: q = 77
        #5ns _if.clk = 1'b0;
        // D: mid-cycle async resets (never at a clock edge, so the RTL is race-free).
        // D1: a few plain cycles.
        repeat (3) cyc();
        // D2: reset pulse while clk is low, entirely between edges.
        #2ns _if.rst = 1'b1;
        #1ns _if.rst = 1'b0;
        #2ns;
        cyc();
        // D3: reset asserted while clk is high (mid-cycle), released while clk is low.
        #5ns _if.clk = 1'b1;
        #1ns _if.rst = 1'b1;
        #4ns _if.clk = 1'b0;
        #2ns _if.rst = 1'b0;
        #3ns;
        cyc();
        // D4: reset held across several clock edges, released mid-cycle while clk is high.
        #1ns _if.rst = 1'b1;
        #4ns;
        repeat (3) begin
            #5ns _if.clk = 1'b1;
            #2ns _if.d = _if.d + 8'd7;
            #3ns _if.clk = 1'b0;
        end
        #5ns _if.clk = 1'b1;
        #2ns _if.rst = 1'b0;
        #3ns _if.clk = 1'b0;
        repeat (3) cyc();
        #5ns $finish;
    end

    // One clock cycle with d changing mid-high-phase (away from both edges).
    task automatic cyc();
        #5ns _if.clk = 1'b1;
        #2ns _if.d = _if.d + 8'd7;
        #3ns _if.clk = 1'b0;
    endtask
endmodule
