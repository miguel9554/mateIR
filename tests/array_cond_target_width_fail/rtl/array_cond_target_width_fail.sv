module array_cond_target_width_fail(input logic [7:0] a);
    logic [7:0] x [0:1]; logic [8:0] y [0:1];
    assign x = '{a, a};
    assign y = a[0] ? x : x;
endmodule
