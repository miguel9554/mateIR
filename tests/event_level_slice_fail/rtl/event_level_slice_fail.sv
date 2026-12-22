module event_level_slice_fail (
    input logic [3:0] a,
    output logic q
);
    always @(a[3:0]) q = ^a;
endmodule
