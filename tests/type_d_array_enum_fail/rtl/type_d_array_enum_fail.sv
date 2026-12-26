module type_d_array_enum_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    a_t T[2]; b_t S[2];
    assign S = '{C, D};
    assign T = S;
endmodule
