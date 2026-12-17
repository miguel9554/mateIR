// A function local read whole while only t[3:0] is written: error at the read.
module rba_func_local_partial_fail (input logic [3:0] a, output logic [7:0] y);
    function automatic logic [7:0] f(input logic [3:0] v);
        logic [7:0] t;
        t[3:0] = v;
        return t;            // whole read of a half-written local
    endfunction
    assign y = f(a);
endmodule
