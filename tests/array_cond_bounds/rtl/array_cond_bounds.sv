module array_cond_bounds(input logic clk, rst_n, input logic [7:0] a, output logic [15:0] q, q_plain);
    logic [7:0] x [0:1], y [0:1];
    logic [7:0] s [1:0];
    assign x = '{a, ~a}; assign s = '{~a, a};
    assign y = a[0] ? x : s;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 16'd0;
        else q <= {y[0], y[1]};
    always_ff @(posedge clk) q_plain <= {y[0], y[1]};
endmodule
