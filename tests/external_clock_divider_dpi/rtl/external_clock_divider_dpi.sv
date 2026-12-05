// Model flops on a clock made by an external divider sample a clk_i-domain
// counter. The divided edge arrives in the NBA region of the clk_i edge, so the
// divided-domain flops must see the already-updated counter, as in RTL.
module external_clock_divider_dpi (
    input  logic       clk_i,
    input  logic       rst_n,
    output logic [7:0] cnt_o,
    output logic [7:0] s_o,
    output logic [7:0] t_o
);
    logic       dclk;
    logic [7:0] cnt;
    logic [7:0] s;
    logic [7:0] t;

    always_ff @(posedge clk_i or negedge rst_n) begin
        if (!rst_n) cnt <= 8'd0;
        else        cnt <= cnt + 8'd1;
    end

    ext_div u_div (.clk_i(clk_i), .clk_o(dclk));

    always_ff @(posedge dclk or negedge rst_n) begin
        if (!rst_n) s <= 8'd0;
        else        s <= cnt;
    end
    // No async reset.
    always_ff @(posedge dclk) t <= t + s;

    assign cnt_o = cnt;
    assign s_o   = s;
    assign t_o   = t;
endmodule
