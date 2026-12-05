// dg is a top input synchronous to the clock made by the external gate (top
// sidecar source u_cg.clk_o); gated flops sample it. The gated state is
// exposed at top outputs in the same domain.
module external_clock_sync_input_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic       en,
    input  logic [7:0] dg,
    output logic [7:0] q_o,
    output logic [7:0] g_q_o,
    output logic [7:0] g_acc_o
);
    logic       en_q;
    logic       gclk;
    logic [7:0] q;
    logic [7:0] g_q;
    logic [7:0] g_acc;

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

    always_ff @(posedge gclk or negedge rst_n) begin
        if (!rst_n) g_acc <= 8'd0;
        else        g_acc <= g_acc + dg;
    end
    always_ff @(posedge gclk) g_q <= dg;

    assign q_o     = q;
    assign g_q_o   = g_q;
    assign g_acc_o = g_acc;
endmodule
