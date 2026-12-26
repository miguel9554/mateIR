module type_d_enum_integer_const_return_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    function automatic a_t f(); return 1; endfunction
    localparam a_t K = f();
endmodule
