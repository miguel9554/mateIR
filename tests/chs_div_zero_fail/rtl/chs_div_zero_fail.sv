module chs_div_zero_fail(input logic [7:0] a, output logic [7:0] y);
    always_comb y = a / 8'd0;
endmodule
