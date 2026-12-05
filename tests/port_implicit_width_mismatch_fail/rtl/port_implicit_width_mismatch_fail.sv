// IEEE 1800-2023 23.3.2.3: an implicit .name connection requires equivalent types, so a width
// mismatch is an error (use an explicit .x(expr) connection to convert).
module pimw_child (
    input  wire [7:0] x,
    output wire [7:0] y
);
    assign y = x;
endmodule

module port_implicit_width_mismatch_fail (
    input  wire [3:0] x,
    output wire [7:0] y
);
    pimw_child u (.x, .y);
endmodule
