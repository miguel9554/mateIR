package types;
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef logic [7:0] row_t [2];
    typedef logic signed [7:0] src_t [2];
    typedef struct {row_t row;} box_t;
endpackage
module child #(parameter types::row_t P = '{8'h0, 8'h0})();
endmodule
module type_d_const_parameter_sign_fail(input logic clk);
    localparam types::src_t source = '{8'h1, 8'h2};
    child #(.P(source)) u();
endmodule
