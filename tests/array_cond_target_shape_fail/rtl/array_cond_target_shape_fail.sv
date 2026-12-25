module array_cond_target_shape_fail(input logic [7:0] a);
    logic [7:0] x [0:1], y [0:2];
    assign x = '{a, a};
    assign y = a[0] ? x : x;
endmodule
