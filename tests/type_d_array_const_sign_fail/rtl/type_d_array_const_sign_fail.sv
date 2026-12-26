module type_d_array_const_sign_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    localparam logic signed S[2] = '{1'b1, 1'b0};
    localparam logic T[2] = S;
endmodule
