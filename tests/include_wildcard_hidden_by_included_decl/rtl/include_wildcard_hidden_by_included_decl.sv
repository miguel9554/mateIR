// The included file declares a local W that hides p::W (2) from there on: v is 4+1 bits wide.
package include_wildcard_hidden_by_included_decl_p;
    localparam int W = 2;
endpackage

module include_wildcard_hidden_by_included_decl (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [4:0] a,
    output wire [7:0] y
);
    import include_wildcard_hidden_by_included_decl_p::*;
`include "include_wildcard_hidden_by_included_decl.svh"
    localparam int K = W + 1;
    logic [K-1:0] v;
    assign v = a;
    assign y = {3'b0, v};
endmodule
