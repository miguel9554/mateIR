package poe_pkg;
    typedef enum logic [1:0] {M_A = 2'd0, M_B = 2'd1, M_C = 2'd2} mode_e;
endpackage

module poe_child import poe_pkg::*; #(parameter mode_e M = M_A) (output logic [7:0] y);
    assign y = {6'b0, M};
endmodule

module param_override_enum_int_fail (input logic clk, output logic [7:0] y);
    logic [7:0] w;
    poe_child #(.M(2)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
