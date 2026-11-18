// An explicit enum value outside the base type's range is an error (IEEE 1800-2023 6.19):
// 15 is not in -8..7, the range of logic signed [3:0]; it is not reinterpreted as -1.
module enum_value_range_signed_fail (
    input  wire        clk,
    output logic [3:0] y
);
    typedef enum logic signed [3:0] {A = 15} e_t;
    always_ff @(posedge clk) y <= A;
endmodule
