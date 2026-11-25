// Flops in the same module as an external clock gate, clocked by its output:
// directly, and through an `assign` alias. The input clock and async reset are
// also reached through aliases. Each must behave exactly as if the flop were
// clocked by the input or the external output itself.
module external_clock_same_module_static (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    input  logic d,
    input  logic dg,
    output logic qi,
    output logic qd,
    output logic qa
);
    logic en_q, g, ga, ci, r;

    assign ga = g;
    assign ci = clk;
    assign r  = rst_n;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) en_q <= 1'b0;
        else        en_q <= en;
    end

    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g));

    always_ff @(posedge ci or negedge r) begin
        if (!r) qi <= 1'b0;
        else    qi <= d;
    end

    always_ff @(posedge g)  qd <= dg;
    always_ff @(posedge ga) qa <= dg;
endmodule
