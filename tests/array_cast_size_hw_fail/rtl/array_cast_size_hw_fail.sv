module array_cast_size_hw_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:0];
    row_t y;
    assign y = row_t'(a[6:0]);
endmodule
