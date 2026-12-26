module type_d_enum_increment_fail(input logic [1:0] d, output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef enum logic [1:0] {C, D} b_t;
    a_t e;
    always_comb begin
        e = A;
        e++;
    end
endmodule
