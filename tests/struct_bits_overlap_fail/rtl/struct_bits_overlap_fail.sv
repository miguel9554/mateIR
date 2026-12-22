module struct_bits_overlap_fail (input logic [7:0] d, output logic [7:0] o);
    typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
    w_t s;
    assign s[3:0] = d[3:0];
    assign s.b = d[6:4];
    assign s.a[2] = d[7];
    assign o = s;
endmodule
