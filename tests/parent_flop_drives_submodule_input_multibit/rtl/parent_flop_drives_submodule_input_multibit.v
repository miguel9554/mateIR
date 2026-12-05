module parent_flop_drives_submodule_input_multibit (input logic clk, input logic rst_n, input logic [7:0] d, output logic [7:0] o);
    logic [7:0] d_q;
    always_ff @(posedge clk or negedge rst_n) if (!rst_n) d_q <= 8'd0; else d_q <= d;
    parent_flop_drives_submodule_input_multibit_sub u (.clk(clk), .rst_n(rst_n), .d(d_q), .o(o));
endmodule
module parent_flop_drives_submodule_input_multibit_sub (input logic clk, input logic rst_n, input logic [7:0] d, output logic [7:0] o);
    always_ff @(posedge clk or negedge rst_n) if (!rst_n) o <= 8'd0; else o <= o + d;
endmodule
