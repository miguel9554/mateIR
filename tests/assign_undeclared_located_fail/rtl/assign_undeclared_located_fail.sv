module assign_undeclared_located_fail (
    input  logic a,
    output logic y
);
    assign y = a;
    assign nope = a;
endmodule
