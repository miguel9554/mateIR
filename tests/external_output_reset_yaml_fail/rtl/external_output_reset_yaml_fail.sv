// A reset sourced from an external module's output is not supported: the
// output is not a top input, so there is no reset domain to resolve it to.
module external_output_reset_yaml_fail (
    input  logic       clk_i,
    input  logic [7:0] d,
    output logic [7:0] q
);
    logic rst_n;

    ext_rstgen u_rg (.clk_i(clk_i), .rst_o(rst_n));
    rst_leaf u_leaf (.clk(clk_i), .rst_n(rst_n), .d(d), .q(q));
endmodule
