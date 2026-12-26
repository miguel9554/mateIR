module type_d_enum_integer_constant_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    localparam a_t K = 1;
endmodule
