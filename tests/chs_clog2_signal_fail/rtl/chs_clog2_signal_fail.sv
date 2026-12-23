module chs_clog2_signal_fail(input logic [7:0] a, output logic [7:0] y);
    always_comb y = 8'($clog2(a));
endmodule
