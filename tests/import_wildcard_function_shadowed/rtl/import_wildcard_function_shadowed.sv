// A module function hides a wildcard-imported function of the same name.
module import_wildcard_function_shadowed (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import import_wildcard_function_shadowed_p::*;
    function automatic logic [7:0] f(input logic [7:0] x);
        f = x ^ 8'h5a;
    endfunction
    assign y = f(a);
endmodule
