module spbo_child (input logic [3:0] d, output logic [3:0] q);
    assign q = d;
endmodule
module struct_port_bits_overlap_fail (input logic [7:0] d, output logic [7:0] o);
    typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
    w_t s;
    spbo_child u (.d(d[3:0]), .q(s[5:2]));
    assign s.a = d[6:4];
    assign s[1:0] = d[1:0];
    assign o = s;
endmodule
