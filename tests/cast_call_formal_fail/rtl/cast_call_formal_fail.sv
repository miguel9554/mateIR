module cast_call_formal_fail;
    localparam int n = 16;
    function automatic int h(input int n);
        return $clog2(n)'(15);
    endfunction
    localparam int BAD = h(8);
endmodule
