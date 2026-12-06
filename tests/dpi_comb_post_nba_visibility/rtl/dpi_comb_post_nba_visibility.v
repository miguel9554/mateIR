module dpi_comb_post_nba_visibility (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] din,
    input  wire [7:0] obs_in,
    output wire [7:0] gpio,
    output wire [7:0] cnt_o,
    output wire [7:0] obs_o
);
    reg [7:0] q;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else        q <= q + 8'd1;
    end

    assign gpio  = q ^ din;
    // obs_o echoes a TB snapshot back so the checker compares it.
    assign cnt_o = ~q;
    assign obs_o = ~obs_in;
endmodule
