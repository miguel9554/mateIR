module type_d_array_sign_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    logic T[2]; logic signed S[2];
    assign S = '{1'b1, 1'b0};
    assign T = S;
endmodule
