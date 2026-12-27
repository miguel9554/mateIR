module constant_bits_unpacked_operand_fail(input logic clk);
    logic a [2];
    localparam int K = $bits(8'd1 << a);
endmodule
