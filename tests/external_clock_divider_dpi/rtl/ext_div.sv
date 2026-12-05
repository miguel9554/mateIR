// External (black-box) clock divider: clk_o is a flop output, so it rises in the
// NBA region of the clk_i edge, after the clk_i-domain flops have updated.
module ext_div (
    input  logic clk_i,
    output logic clk_o
);
    logic div = 1'b0;
    always_ff @(posedge clk_i) div <= ~div;
    assign clk_o = div;
endmodule
