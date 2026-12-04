// u2 is clocked by clk2, but its y_i (declared sync to u2's clk_i) is driven from clk.
module external_input_wrong_instance_clock_fail (input logic clk, input logic clk2, input logic d, input logic as, input logic e, output logic q, output logic q2);
    logic g1, g2, z1, z2, x1, x2, y1, y2;
    always_ff @(posedge clk)  x1 <= d;
    always_ff @(posedge clk2) x2 <= e;
    always_ff @(posedge clk) y1 <= d;
    always_ff @(posedge clk2) y2 <= e;
    ext_box u1 (.clk_i(clk),  .x_i(x1), .y_i(y1), .a_i(as), .clk_o(g1), .z_o(z1));
    ext_box u2 (.clk_i(clk2), .x_i(x2), .y_i(y1), .a_i(as), .clk_o(g2), .z_o(z2));
    always_ff @(posedge g1) q <= z1;
    always_ff @(posedge g2) q2 <= z2;
endmodule
