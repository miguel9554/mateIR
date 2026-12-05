// A package constant sizes declarations both through a wildcard import and as p::W.
package import_const_width_wildcard_and_scoped_pass_p;
    localparam int W = 8;
    localparam int K = 3;
endpackage

module import_const_width_wildcard_and_scoped_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import import_const_width_wildcard_and_scoped_pass_p::*;
    logic [W-1:0] x;
    logic [import_const_width_wildcard_and_scoped_pass_p::W-1:0] z;
    logic [K-1:0] k;
    assign x = a;
    assign z = a ^ 8'h0f;
    assign k = a[K-1:0];
    assign y = x + z + {5'd0, k};
endmodule
