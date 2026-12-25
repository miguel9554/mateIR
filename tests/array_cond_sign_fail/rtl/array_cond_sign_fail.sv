module array_cond_sign_fail(input logic [7:0] a);
    logic [7:0] x [0:1], y [0:1];
    logic signed [7:0] s [0:1];
    assign x = '{a, a}; assign s = '{a, a};
    assign y = a[0] ? x : s;
endmodule
