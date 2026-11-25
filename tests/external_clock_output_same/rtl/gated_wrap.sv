module gated_wrap (
    input  logic       gclk,
    input  logic       rst_n,
    output logic [7:0] cnt
);
    gated_leaf u_leaf (.clk(gclk), .rst_n(rst_n), .cnt(cnt));
endmodule
