// A net declared in the module hides the wildcard-imported constant of the same name; a
// net is not a constant, so it cannot size a declaration.
package pa;
    localparam int W = 4;
endpackage

module const_context_net_not_constant_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import pa::*;
    logic [7:0] W;
    logic [W-1:0] x;
    assign W = a;
    assign x = a[3:0];
    assign y = {4'd0, x};
endmodule
