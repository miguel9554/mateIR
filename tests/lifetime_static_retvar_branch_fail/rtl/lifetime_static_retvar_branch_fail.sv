// Static function: the return variable is unassigned when the condition is false.
module lifetime_static_retvar_branch_fail (input logic [7:0] a, output logic [7:0] y);
    function logic [7:0] f(input logic [7:0] v);
        if (v[0]) f = v;
    endfunction
    assign y = f(a);
endmodule
