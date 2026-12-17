// Static function: the local is only partly written when it is read.
module lifetime_static_partial_read_fail (input logic [7:0] a, output logic [7:0] y);
    function static logic [7:0] f(input logic [7:0] v);
        logic [7:0] t;
        t[3:0] = v[3:0];
        return t;
    endfunction
    assign y = f(a);
endmodule
