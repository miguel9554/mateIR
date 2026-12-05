// An explicit enum value outside the base type's range is an error (IEEE 1800-2023 6.19):
// -1 is not in 0..15, the range of logic [3:0]; it is not reinterpreted as 4'hF.
module enum_value_range_fail (
    input  wire        clk,
    output logic [3:0] y
);
    typedef enum logic [3:0] {A = -1} e_t;
    always_ff @(posedge clk) y <= A;
endmodule
