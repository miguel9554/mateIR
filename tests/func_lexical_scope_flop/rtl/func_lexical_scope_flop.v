// A module-level function reads the MODULE a_i, even when called from a generate
// block that declares its own flop named a_i (lexical scoping, IEEE 1800 23.9).
module func_lexical_scope_flop (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a_i,
    input  wire [7:0] b_i,
    input  wire [7:0] c,
    output wire [7:0] o,
    output wire [7:0] q
);
    function automatic logic [7:0] rx(input logic [7:0] d);
        rx = a_i + d;
    endfunction

    if (1) begin : g
        reg [7:0] a_i;
        always @(posedge clk) a_i <= b_i;
        assign o = rx(c);
        assign q = a_i;
    end
endmodule
