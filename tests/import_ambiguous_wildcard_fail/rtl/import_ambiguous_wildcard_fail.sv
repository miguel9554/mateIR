package p1;
    localparam logic [7:0] S = 8'd1;
endpackage

package p2;
    localparam logic [7:0] S = 8'd2;
endpackage

module import_ambiguous_wildcard_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import p1::*;
    import p2::*;
    assign y = a + S;
endmodule
