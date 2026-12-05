// A module-level function sees the MODULE localparam K, not a generate-local K
// of the block it is called from.
module func_lexical_scope_param (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] c,
    output wire [7:0] o,
    output wire [7:0] q
);
    localparam K = 5;
    function automatic logic [7:0] addk(input logic [7:0] d);
        addk = d + K;
    endfunction

    if (1) begin : g
        localparam K = 100;
        assign o = addk(c);
        assign q = c + K;
    end
endmodule
