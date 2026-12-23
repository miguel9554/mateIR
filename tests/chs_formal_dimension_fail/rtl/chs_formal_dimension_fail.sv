module chs_formal_dimension_fail(input logic [7:0] a, output logic [7:0] y);
    function automatic logic [7:0] f(int n, logic [7:0] data);
        logic [n-1:0] tmp;
        tmp = 8'(data);
        return 8'(tmp);
    endfunction
    always_comb y = f(5, a);
endmodule
