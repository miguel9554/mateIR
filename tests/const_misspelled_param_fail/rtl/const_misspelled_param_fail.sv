// A misspelled parameter in a constant expression is a located error.
module const_misspelled_param_fail #(
    parameter WIDTH = 8
) (
    input  wire             clk,
    input  wire             rst_n,
    input  wire [WIDTH-1:0] a,
    output wire [WIDTH-1:0] y
);
    logic [WIDHT-1:0] x;
    assign x = a;
    assign y = x;
endmodule
