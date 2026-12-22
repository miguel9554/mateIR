module unpacked_struct_select_write_fail (input logic [7:0] d, output logic [7:0] o);
    typedef struct { logic [7:0] x; logic [7:0] y; } pair_t;
    pair_t s;
    assign s[3:0] = d[3:0];
    assign o = s.x;
endmodule
