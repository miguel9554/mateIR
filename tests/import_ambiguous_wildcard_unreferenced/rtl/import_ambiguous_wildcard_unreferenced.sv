// S is potentially visible from two wildcard imports but never referenced: legal.
// A and B each come from one package.
module import_ambiguous_wildcard_unreferenced (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import import_ambiguous_wildcard_unreferenced_p1::*;
    import import_ambiguous_wildcard_unreferenced_p2::*;
    assign y = a + A + B;
endmodule
