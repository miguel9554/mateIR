module chs_div_nonpower_fail(input logic [7:0] a, output logic [7:0] y);
    always_comb y = a / 8'd3;
endmodule
