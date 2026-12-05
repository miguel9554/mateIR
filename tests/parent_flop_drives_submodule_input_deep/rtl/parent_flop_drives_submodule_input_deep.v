module parent_flop_drives_submodule_input_deep (input logic clk, input logic rst_n, input logic en, output logic [7:0] o);
    logic en_q;
    always_ff @(posedge clk or negedge rst_n) if (!rst_n) en_q <= 1'b0; else en_q <= en;
    parent_flop_drives_submodule_input_deep_mid u_mid (.clk(clk), .rst_n(rst_n), .en(en_q), .o(o));
endmodule
module parent_flop_drives_submodule_input_deep_mid (input logic clk, input logic rst_n, input logic en, output logic [7:0] o);
    parent_flop_drives_submodule_input_deep_leaf u_leaf (.clk(clk), .rst_n(rst_n), .en(en), .o(o));
endmodule
module parent_flop_drives_submodule_input_deep_leaf (input logic clk, input logic rst_n, input logic en, output logic [7:0] o);
    always_ff @(posedge clk or negedge rst_n) if (!rst_n) o <= 8'd0; else if (en) o <= o + 8'd1;
endmodule
