module type_d_enum_assign_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    a_t a; b_t b;
    assign b = C;
    assign a = b;
endmodule
