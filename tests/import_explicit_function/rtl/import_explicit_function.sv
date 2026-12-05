// An explicit import makes a package function callable unqualified.
module import_explicit_function (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import import_explicit_function_p::f;
    assign y = f(a);
endmodule
