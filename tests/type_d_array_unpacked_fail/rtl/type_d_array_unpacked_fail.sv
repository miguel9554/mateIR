module type_d_array_unpacked_fail(input logic clk);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    logic [1:0] T; logic S[2];
    assign S = '{1'b1, 1'b0};
    assign T = S;
endmodule
