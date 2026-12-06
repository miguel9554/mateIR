module dpi_comb_group_feedback (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] din,
    input  wire       irq_ack,
    output wire [7:0] gpio,
    output wire       irq_pend
);
    reg [7:0] q;
    reg       q2;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else        q <= q + 8'd1;
    end

    // No async reset on q2.
    always @(posedge clk) begin
        q2 <= ~q2 ^ din[0];
    end

    // gpio depends only on din; irq_pend only on irq_ack. A TB that feeds
    // irq_ack from gpio[0] must not form a wrapper-made comb loop.
    assign gpio     = q ^ din;
    assign irq_pend = q2 & irq_ack;
endmodule
