module type_d_array_const_width_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    localparam logic [1:0] S[2] = '{2'd1, 2'd0};
    localparam logic [2:0] T[2] = S;
endmodule
