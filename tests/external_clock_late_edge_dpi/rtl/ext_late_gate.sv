// External clock gate whose clock output lands a delta late: the #0 moves the
// assignment of clk_o to the inactive region, after the active-region flops of
// the ungated clock have already run. Real RTL flops on clk_o still sample
// pre-NBA values.
module ext_late_gate (
    input  logic clk_i,
    input  logic en_i,
    output logic clk_o
);
    logic en_latch;
    always_latch begin
        if (!clk_i) en_latch = en_i;
    end
    always @(clk_i or en_latch) begin
        #0 clk_o = clk_i & en_latch;
    end
endmodule
