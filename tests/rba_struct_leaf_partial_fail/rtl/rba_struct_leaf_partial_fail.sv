// Leaf f.hi of the struct return variable only has [1:0] written.
module rba_struct_leaf_partial_fail (input logic [3:0] a, output logic [7:0] y);
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } nib_t;
    function automatic nib_t f(input logic [3:0] v);
        f.lo = v;
        f.hi[1:0] = v[1:0];
    endfunction
    assign y = f(a);
endmodule
