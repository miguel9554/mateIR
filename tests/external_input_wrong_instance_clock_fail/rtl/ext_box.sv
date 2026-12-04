module ext_box (input logic clk_i, input logic x_i, input logic y_i, input logic a_i, output logic clk_o, output logic z_o);
    logic l;
    always_latch begin
        if (!clk_i) l = x_i;
    end
    assign clk_o = clk_i & l;
    assign z_o = y_i ^ a_i;
endmodule
