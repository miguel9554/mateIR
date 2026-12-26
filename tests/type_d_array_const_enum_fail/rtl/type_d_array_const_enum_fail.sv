module type_d_array_const_enum_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    localparam b_t S[2] = '{C, D};
    localparam a_t T[2] = S;
endmodule
