module type_d_array_const_packed_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    localparam logic [1:0] S = 2'b10;
    localparam logic T[2] = S;
endmodule
