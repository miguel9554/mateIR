// External (black-box) reset generator: only its port list is extracted.
module ext_rstgen (
    input  logic clk_i,
    output logic rst_o
);
    initial rst_o = 1'b0;
endmodule
