// An operator on enums returns a vector (IEEE 1800-2023 6.19.3), in an arm of ?: too.
module type_d_cond_enum_or_fail(input logic c, input logic [5:0] d, output logic [1:0] q);
    typedef enum logic [1:0] {A, B, C, D} e_t;
    e_t e1, e2, e3, t;
    assign {e1, e2, e3} = {e_t'(d[1:0]), e_t'(d[3:2]), e_t'(d[5:4])};
    assign t = c ? (e1 | e2) : e3;
    assign q = t;
endmodule
