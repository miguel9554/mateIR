module import_unknown_package_fail (
    input  wire [7:0] a,
    output wire [7:0] y
);
    import no_such_pkg::*;
    assign y = a;
endmodule
