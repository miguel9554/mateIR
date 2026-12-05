// Two enum members with the same value are an error (IEEE 1800-2023 6.19): C is B + 1 = 1,
// which A already has.
module enum_duplicate_value_fail (
    input  wire       clk,
    output logic [1:0] y
);
    typedef enum logic [1:0] {A = 1, B = 0, C} e_t;
    always_ff @(posedge clk) y <= A;
endmodule
