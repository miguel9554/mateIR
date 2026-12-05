// The wrapper's clock and reset inputs feed ONLY the external clock gate: no flop
// in the wrapper uses them. Their classification comes entirely from the
// external module's declared clock/reset inputs (its domains sidecar), in
// both yaml and infer mode.
module gated_wrap (
    input  logic c,
    input  logic r,
    input  logic en,
    input  logic d,
    output logic q
);
    logic g;
    ext_clkgate u1 (.clk_i(c), .rst_n(r), .en_i(en), .clk_o(g));
    gated_leaf la (.clk(g), .d(d), .q(q));
endmodule
