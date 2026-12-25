module array_direct_pattern_select_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    logic [7:0] y;
    assign y = row_t'{a, a}[0];
endmodule
