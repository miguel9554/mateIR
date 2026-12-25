module array_pattern_prefix_const_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    typedef logic [3:0] wrong_t [0:1];
    localparam row_t Y = wrong_t'{4'd1, 4'd2};
endmodule
