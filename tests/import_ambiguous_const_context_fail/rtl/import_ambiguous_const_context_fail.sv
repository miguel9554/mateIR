// An ambiguous wildcard name used only in a constant context (a packed width) is reported
// where it is referenced (IEEE 1800-2023 26.3), located.
package p1;
    localparam int W = 4;
endpackage

package p2;
    localparam int W = 8;
endpackage

module import_ambiguous_const_context_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import p1::*;
    import p2::*;
    logic [W-1:0] x;
    assign x = a[3:0];
    assign y = {4'd0, x};
endmodule
