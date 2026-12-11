// Child with a struct port and a generate block.
module mq_lane
    import mateq_domains_pkg::*;
#(
    parameter bit REGISTER = 1'b1
) (
    input  wire   clk,
    input  wire   rst_n,
    input  beat_t beat_in,
    output beat_t beat_out
);
    if (REGISTER) begin : g_reg
        beat_t beat_q;
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) beat_q <= '0;
            else        beat_q <= beat_in;
        end
        assign beat_out = beat_q;
    end else begin : g_comb
        assign beat_out = beat_in;
    end
endmodule
