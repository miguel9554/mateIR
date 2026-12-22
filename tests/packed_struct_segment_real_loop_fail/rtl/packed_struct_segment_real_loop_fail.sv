module packed_struct_segment_real_loop_fail (input logic [2:0] d, output logic [7:0] o);
    typedef struct packed { logic [2:0] a, b; logic [1:0] c; } word_t;
    word_t w;
    assign w.a = d ^ w.b;
    assign w[4:0] = w[7:3];
    assign o = w;
endmodule
