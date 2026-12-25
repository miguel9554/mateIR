module array_pattern_prefix_hw_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    typedef logic [3:0] wrong_t [0:1];
    row_t y;
    assign y = wrong_t'{a, a};
endmodule
