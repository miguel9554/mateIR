// The gated clock of an external clock gate is wired straight into the clock
// input of a second external module (a pass-through net in the DPI wrapper,
// not a model output). The second external's flop output reaches a top output
// through the model.
module external_clock_feeds_external_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic       en,
    input  logic [7:0] dg,
    output logic [7:0] m_o,
    output logic [7:0] r_o
);
    logic       en_q;
    logic       gclk;
    logic [7:0] r_q;
    logic [7:0] m;
    logic [7:0] q;

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) begin
            en_q <= 1'b0;
            q    <= 8'd0;
        end else begin
            en_q <= en;
            q    <= q + 8'd1;
        end
    end

    ext_clkgate u_cg (.clk_i(clk_i), .en_i(en_q), .clk_o(gclk));
    ext_reg     u_r  (.clk_i(gclk), .d_i(dg ^ m), .q_o(r_q));

    // Model flop on the gated clock sampling the second external's output.
    always_ff @(posedge gclk or negedge rst_n) begin
        if (!rst_n) m <= 8'd0;
        else        m <= m + r_q;
    end

    assign m_o = m;
    assign r_o = r_q;
endmodule
