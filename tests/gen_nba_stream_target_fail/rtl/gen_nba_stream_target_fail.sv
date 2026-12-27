module gen_nba_stream_target_fail (
    input  wire       clk,
    input  wire [7:0] a_i,
    output wire [7:0] y_o
);
    if (1) begin : g
        reg [3:0] hi_r, lo_r;
        always @(posedge clk) {<<{hi_r, lo_r}} <= a_i;
        assign y_o = {hi_r, lo_r};
    end
endmodule
