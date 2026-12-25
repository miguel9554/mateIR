module array_cond_width_fail(input logic [7:0] a);
    logic [7:0] x [0:1], y [0:1];
    logic [3:0] s [0:1];
    assign x = '{a, a}; assign s = '{a[3:0], a[3:0]};
    assign y = a[0] ? x : s;
endmodule
