// External (black-box) clock gate with an async-reset input: only its port list
// is extracted. Its clk_i and rst_n are only ever driven through a wrapper.
module ext_clkgate (
    input  logic clk_i,
    input  logic rst_n,
    input  logic en_i,
    output logic clk_o
);
    logic en_latch;
    always_latch begin
        if (!rst_n) en_latch = 1'b0;
        else if (!clk_i) en_latch = en_i;
    end
    assign clk_o = clk_i & en_latch;
endmodule
