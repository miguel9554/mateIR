// A package function resolves K in its own package, not at the call site where the
// module declares a different K.
module import_pkg_function_uses_pkg_const (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y,
    output wire [7:0] z
);
    import import_pkg_function_uses_pkg_const_p::addk;
    localparam logic [7:0] K = 8'd100;
    assign y = addk(a);
    assign z = a + K;
endmodule
