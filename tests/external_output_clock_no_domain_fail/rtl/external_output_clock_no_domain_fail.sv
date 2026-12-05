// The external's sidecar does not declare its clk_o to be a clock, yet the
// design clocks a submodule with it: mate cannot know what that clock is.
module external_output_clock_no_domain_fail (
    input  logic clk_i,
    input  logic rst_n,
    input  logic en
);
    logic gclk;
    logic [7:0] cnt;

    ext_clkgate u_cg (.clk_i(clk_i), .en_i(en), .clk_o(gclk));
    gated_leaf u_a (.clk(gclk), .rst_n(rst_n), .cnt(cnt));
endmodule
