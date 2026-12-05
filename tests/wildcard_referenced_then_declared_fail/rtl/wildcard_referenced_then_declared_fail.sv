// A wildcard-imported name that is referenced and then declared locally in the same scope is
// an error (IEEE 1800-2023 26.3).
package pa;
    localparam int W = 4;
endpackage

module wildcard_referenced_then_declared_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import pa::*;
    localparam int X = W;
    localparam int W = 3;
    assign y = a + X;
endmodule
