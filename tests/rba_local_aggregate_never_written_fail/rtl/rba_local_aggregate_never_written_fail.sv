// Leaf s.hi of a struct local is never written.
module rba_local_aggregate_never_written_fail (input logic [3:0] a, output logic [7:0] y);
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } nib_t;
    function automatic logic [7:0] f(input logic [3:0] v);
        nib_t s;
        s.lo = v;
        return s;
    endfunction
    assign y = f(a);
endmodule
