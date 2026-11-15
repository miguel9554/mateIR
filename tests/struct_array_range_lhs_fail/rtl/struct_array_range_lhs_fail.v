// Range-select on a packed array of structs is not supported (LHS).
module struct_array_range_lhs_fail (input wire [31:0] in, output wire [31:0] out);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;
    s_t [3:0] sa;
    assign sa[0] = in[7:0];
    assign sa[2:1] = in[23:8];
    assign sa[3] = in[31:24];
    assign out = sa;
endmodule
