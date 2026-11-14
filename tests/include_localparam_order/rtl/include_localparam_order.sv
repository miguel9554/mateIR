// A localparam from an included file is used by a later localparam in the including file.
module include_localparam_order (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [4:0] a,
    output wire [7:0] y
);
`include "include_localparam_order.svh"
    localparam int V = W + 1;
    logic [V-1:0] v;
    assign v = a;
    assign y = {3'b0, v};
endmodule
