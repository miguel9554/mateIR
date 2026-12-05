// b is clocked through an external clock buffer (a forwarded clock: the same
// domain and the same edges as clk_i). a and b cross-sample each other.
module external_clock_forwarded_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] a_o,
    output logic [7:0] b_o
);
    logic       bclk;
    logic [7:0] a;
    logic [7:0] b;

    ext_fwd u_fwd (.clk_i(clk_i), .clk_o(bclk));

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) a <= 8'h01;
        else        a <= b + d;
    end

    // No async reset on the forwarded-clock flop.
    always_ff @(posedge bclk) b <= a;

    assign a_o = a;
    assign b_o = b;
endmodule
