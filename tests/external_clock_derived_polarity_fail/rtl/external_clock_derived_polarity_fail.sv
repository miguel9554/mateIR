// derived_from names a domain the sidecar does not declare: load error.
module external_clock_derived_polarity_fail (
    input  logic       clk_i,
    input  logic       en,
    output logic [7:0] q,
    output logic [7:0] g_o
);
    logic       en_q, gclk;
    logic [7:0] cnt;

    always_ff @(posedge clk_i) begin
        en_q <= en;
        q    <= q + 8'd1;
    end

    ext_clkgate u_cg (.clk_i(clk_i), .en_i(en_q), .clk_o(gclk));

    always_ff @(posedge gclk) cnt <= cnt + 8'd1;

    assign g_o = cnt;
endmodule
