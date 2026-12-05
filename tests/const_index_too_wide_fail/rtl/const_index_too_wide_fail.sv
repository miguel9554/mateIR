// A constant index wider than 64 bits is a constant too wide for the select, a located error
// (not a silent dynamic select).
module const_index_too_wide_fail (
    input  logic [7:0] a,
    output logic       y
);
    assign y = a[65'h1_0000_0000_0000_0000];
endmodule
