// The implicit return variable only has [3:0] written when the function ends.
module rba_func_retvar_partial_fail (input logic [3:0] a, output logic [7:0] y);
    function automatic logic [7:0] f(input logic [3:0] v);
        f[3:0] = v;
    endfunction
    assign y = f(a);
endmodule
