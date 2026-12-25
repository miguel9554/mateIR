module array_cast_braces_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    row_t y;
    assign y = row_t'({a[3:0], a, a[7:4]});
endmodule
