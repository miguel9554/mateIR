module net_decl_initializer_multi_driver_fail (
    input  wire       clk,
    input  wire [3:0] a,
    input  wire [3:0] b,
    output reg  [3:0] q
);
    wire [3:0] x = a;
    assign x = b;
    always @(posedge clk) q <= x;
endmodule
