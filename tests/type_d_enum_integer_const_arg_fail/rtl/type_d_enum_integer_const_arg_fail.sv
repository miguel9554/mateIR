module type_d_enum_integer_const_arg_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    function automatic logic f(input a_t x); return x[0]; endfunction
    localparam logic Q = f(1);
endmodule
