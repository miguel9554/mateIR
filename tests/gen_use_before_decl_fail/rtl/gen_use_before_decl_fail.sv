// A name used before its declaration in the same scope must not silently resolve to an outer
// declaration (IEEE 1800-2023 6.20 / 23.9).
module gen_use_before_decl_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    localparam int V = 5;
    generate
        if (1) begin : g
            localparam int K = V;
            localparam int V = 2;
            assign y = a + 8'(K);
        end
    endgenerate
endmodule
