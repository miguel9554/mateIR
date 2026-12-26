module type_d_enum_const_increment_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    function automatic a_t f();
        a_t e = A;
        e++;
        return e;
    endfunction
    localparam a_t K = f();
endmodule
