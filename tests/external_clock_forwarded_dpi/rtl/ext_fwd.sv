// External (black-box) clock buffer: clk_o is clk_i itself.
module ext_fwd (
    input  logic clk_i,
    output logic clk_o
);
    assign clk_o = clk_i;
endmodule
