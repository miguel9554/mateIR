// Both branches write only t[3:0]; the merged local is read whole.
module rba_func_local_branches_partial_fail (input logic s, input logic [3:0] a, b, output logic [7:0] y);
    function automatic logic [7:0] f(input logic sel, input logic [3:0] p, q);
        logic [7:0] t;
        if (sel) t[3:0] = p;
        else     t[3:0] = q;
        return t;
    endfunction
    assign y = f(s, a, b);
endmodule
