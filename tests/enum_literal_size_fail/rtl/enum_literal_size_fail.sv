// A sized literal enum value must have the base type's width (IEEE 1800-2023 6.19).
module enum_literal_size_fail (
    input  wire       clk,
    output logic [1:0] y
);
    typedef enum logic [1:0] {A = 3'd1, B} e_t;
    always_ff @(posedge clk) y <= A;
endmodule
