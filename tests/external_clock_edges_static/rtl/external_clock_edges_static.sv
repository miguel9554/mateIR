module external_clock_edges_static (input logic clk, input logic rst_n, input logic en, input logic d, output logic q, output logic r);
    logic g1, g2, a, b, en_q;
    always_ff @(posedge clk) begin en_q <= en; q <= d; end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r <= 1'b0;
        else        r <= d;
    end
    ext_clkgate u1 (.clk_i(clk), .en_i(en_q), .clk_o(g1));
    ext_clkgate u2 (.clk_i(clk), .en_i(en_q), .clk_o(g2));
    leafp la (.clk(g1), .d(a), .q(a));
    leafn lb (.clk(g2), .d(b), .q(b));
endmodule
