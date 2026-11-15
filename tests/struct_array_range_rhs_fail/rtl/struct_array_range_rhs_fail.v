// Range-select on a packed array of structs is not supported (RHS).
module struct_array_range_rhs_fail (input wire [31:0] in, output wire [15:0] out);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;
    s_t [3:0] sa;
    assign sa = in;
    assign out = sa[2:1];
endmodule
