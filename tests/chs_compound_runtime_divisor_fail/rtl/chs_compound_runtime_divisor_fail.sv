module chs_compound_runtime_divisor_fail(input logic [7:0] a, output logic [31:0] y);
    function automatic int quotient(int n, logic [7:0] data);
        n = 32'(data);
        n += 4;
        return 100 / n;
    endfunction
    assign y = 32'(quotient(4, a));
endmodule
