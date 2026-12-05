// A flop clocked through a MUX of an external output is not a transparent alias
// of it: there is no single clock source, so it must be rejected (as a clock mux
// of inputs is), not silently treated as the external output.
module external_clock_nontransparent_fail (input logic clk, input logic sel, input logic en, input logic d, output logic q);
    logic g, gm, en_q;
    always_ff @(posedge clk) en_q <= en;
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g));
    assign gm = sel ? g : clk;
    always_ff @(posedge gm) q <= d;
endmodule
