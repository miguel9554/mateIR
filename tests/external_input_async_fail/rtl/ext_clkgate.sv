// External (black-box) clock gate: only its port list is extracted. Its clk_o
// is a clock that mate cannot see being made, so the parent's domain facts for
// it come from inference or from the module's domains sidecar.
module ext_clkgate (
    input  logic clk_i,
    input  logic en_i,
    output logic clk_o
);
    logic en_latch;
    always_latch begin
        if (!clk_i) en_latch = en_i;
    end
    assign clk_o = clk_i & en_latch;
endmodule
