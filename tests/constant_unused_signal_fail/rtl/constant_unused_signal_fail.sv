module constant_unused_signal_fail(input logic s);
    localparam int K = 0 && s;
endmodule
