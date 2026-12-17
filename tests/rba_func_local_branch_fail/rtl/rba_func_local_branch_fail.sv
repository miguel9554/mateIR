// Only one branch writes the local, which is read whole after the `if`.
module rba_func_local_branch_fail (input logic s, input logic [3:0] a, b, output logic [7:0] y);
    function automatic logic [7:0] f(input logic sel, input logic [3:0] p);
        logic [7:0] t;
        if (sel) t[3:0] = p;
        return t;
    endfunction
    assign y = f(s, a);
endmodule
