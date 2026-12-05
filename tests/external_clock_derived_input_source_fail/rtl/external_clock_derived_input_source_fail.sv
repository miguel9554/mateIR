// A derived domain's source must be an output port; here it is an input.
module external_clock_derived_input_source_fail (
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
