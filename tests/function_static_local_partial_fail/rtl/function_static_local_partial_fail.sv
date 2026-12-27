module function_static_local_partial_fail(output logic [31:0] y);
    function int f(input int n);
        int t;
        if (n > 3) t = n;
        return t;
    endfunction
    assign y = f(9) + f(1);
endmodule
