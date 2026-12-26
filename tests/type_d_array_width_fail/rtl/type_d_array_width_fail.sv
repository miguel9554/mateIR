module type_d_array_width_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    logic [2:0] T[2]; logic [1:0] S[2];
    assign S = '{2'd1, 2'd0};
    assign T = S;
endmodule
