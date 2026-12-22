module event_level_list_fail (
    input logic a, b,
    output logic q
);
    always @(a or b) q = a ^ b;
endmodule
