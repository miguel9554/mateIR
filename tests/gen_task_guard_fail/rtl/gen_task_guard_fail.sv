module gen_task_guard_fail #(parameter int DEPTH = 0) (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    if (1) begin : outer
        if (DEPTH < 1) $error("DEPTH must be at least 1, got %0d", DEPTH);
        localparam int LAST = 256 % DEPTH;
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= 1'b0;
            else q <= d ^ 1'(LAST);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
