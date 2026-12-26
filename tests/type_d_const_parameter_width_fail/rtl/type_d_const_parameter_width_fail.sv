package types;
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef logic [7:0] row_t [2];
    typedef logic [3:0] src_t [2];
    typedef struct {row_t row;} box_t;
endpackage
module child #(parameter types::row_t P = '{8'h0, 8'h0})();
endmodule
module type_d_const_parameter_width_fail(input logic clk);
    localparam types::src_t source = '{4'h1, 4'h2};
    child #(.P(source)) u();
endmodule
