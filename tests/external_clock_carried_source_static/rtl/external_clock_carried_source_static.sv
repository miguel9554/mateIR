// The top domain 'gclk' is sourced at an external output the sidecar says carries
// the input clock (outputed_at). It is therefore the SAME registry clock as 'clk':
// the flop on the gated clock and the ports declared in 'gclk' are in clk's domain.
module external_clock_carried_source_static (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    input  logic d,
    input  logic dg,
    output logic qi,
    output logic qg
);
    logic en_q, g;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) en_q <= 1'b0;
        else        en_q <= en;
    end

    always_ff @(posedge clk) qi <= d;

    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g));

    always_ff @(posedge g) qg <= dg;
endmodule
