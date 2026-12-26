module gen_task_warning_fail #(parameter int W = 0) (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    $warning("check W=%0d", W);
    if (1) begin : g
        localparam int K = 8 / W;
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= 1'b0;
            else q <= d ^ 1'(K);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
