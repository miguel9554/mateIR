module function_static_counter_fail(output logic [31:0] y);
    function automatic int f(input int n);
        static int c;
        c = c + n;
        return c;
    endfunction
    assign y = f(1) + f(2);
endmodule
