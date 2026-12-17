// `u = t` reads t[7:4] before t[7:4] = q, although t is complete at the end of the body: the check is on the read.
module rba_func_local_midbody_fail (input logic [3:0] a, b, output logic [7:0] y);
    function automatic logic [7:0] f(input logic [3:0] p, q);
        logic [7:0] t, u;
        t[3:0] = p;
        u = t;               // reads t[7:4] before it is assigned
        t[7:4] = q;
        return u ^ t;
    endfunction
    assign y = f(a, b);
endmodule
