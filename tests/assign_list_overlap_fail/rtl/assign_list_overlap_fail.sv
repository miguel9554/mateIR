module assign_list_overlap_fail (input logic [3:0] a, input logic [1:0] b, output logic [3:0] o);
    typedef struct packed { logic [1:0] x, y; } pair_t;
    pair_t v;
    assign v[3:0] = a, v.y = b;
    assign o = v;
endmodule
