// Same, in a function local (bit select and indexed part-select).
module rba_dyn_write_partial_func_fail (input logic [3:0] a, input logic [2:0] idx,
                                  output logic [7:0] y, output logic [7:0] z);
    function automatic logic [7:0] f(input logic [3:0] v, input logic [2:0] i);
        logic [7:0] m;
        m[3:0] = v;
        m[i] = 1'b1;
        return m;
    endfunction
    function automatic logic [7:0] g(input logic [3:0] v, input logic [2:0] i);
        logic [7:0] m;
        m[3:0] = v;
        m[i +: 2] = 2'b11;
        return m;
    endfunction
    assign y = f(a, idx);
    assign z = g(a, idx);
endmodule
