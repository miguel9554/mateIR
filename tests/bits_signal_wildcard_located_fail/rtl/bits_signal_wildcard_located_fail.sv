package bits_signal_wildcard_located_fail_p;
    localparam int W = 2;
endpackage

module bits_signal_wildcard_located_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [4:0] a,
    output wire [7:0] y
);
    import bits_signal_wildcard_located_fail_p::*;
    logic [3:0] S;
    localparam int K = $bits(S);
    assign S = a[3:0];
    assign y = {4'b0, S};
endmodule
