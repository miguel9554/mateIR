module type_d_array_packed_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    logic T[2]; logic [1:0] S;
    assign S = 2'b10;
    assign T = S;
endmodule
