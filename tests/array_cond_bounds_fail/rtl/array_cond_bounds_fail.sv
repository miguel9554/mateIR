module array_cond_bounds_fail(input logic [7:0] a);
    logic [7:0] x [0:1], y [0:1];
    logic [7:0] s [1:0];
    assign x = '{a, a}; assign s = '{a, a};
    assign y = a[0] ? x : s;
endmodule
