// a is in clk_i's domain, b in the clock made by the external gate. The two
// cross-sample each other (a <= b + 3, b <= a), so a gated edge that reads a
// post-edge value of a, or a clk_i edge that reads a post-edge b, shows up
// at the top outputs.
module external_clock_late_edge_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic       en,
    output logic [7:0] a_o,
    output logic [7:0] b_o
);
    logic       en_q;
    logic       gclk;
    logic [7:0] a;
    logic [7:0] b;

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) begin
            en_q <= 1'b0;
            a    <= 8'h01;
        end else begin
            en_q <= en;
            a    <= b + 8'd3;
        end
    end

    ext_late_gate u_cg (.clk_i(clk_i), .en_i(en_q), .clk_o(gclk));

    // No async reset on the gated flop.
    always_ff @(posedge gclk) b <= a;

    assign a_o = a;
    assign b_o = b;
endmodule
