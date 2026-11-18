// An implicit enum value past the base type's maximum is an error (IEEE 1800-2023 6.19):
// B would be 3 + 1, which does not fit logic [1:0].
module enum_overflow_fail (
    input  wire       clk,
    output logic [1:0] y
);
    typedef enum logic [1:0] {A = 3, B} e_t;
    always_ff @(posedge clk) y <= A;
endmodule
