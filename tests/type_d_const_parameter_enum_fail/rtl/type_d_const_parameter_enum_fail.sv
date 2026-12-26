package types;
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef a_t row_t [2];
    typedef b_t src_t [2];
    typedef struct {row_t row;} box_t;
endpackage
module child #(parameter types::row_t P = '{A, B})();
endmodule
module type_d_const_parameter_enum_fail(input logic clk);
    localparam types::src_t source = '{types::C, types::D};
    child #(.P(source)) u();
endmodule
