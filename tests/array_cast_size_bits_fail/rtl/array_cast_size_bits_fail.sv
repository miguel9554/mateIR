module array_cast_size_bits_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    localparam int B = $bits(row_t'(8'h12));
endmodule
