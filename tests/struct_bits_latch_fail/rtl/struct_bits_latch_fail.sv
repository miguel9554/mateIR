module struct_bits_latch_fail (input logic c, input logic [7:0] d, output logic [7:0] o);
    typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
    w_t s;
    always_comb begin
        s[7:6] = d[7:6];
        s[1:0] = d[1:0];
        if (c) s[5:2] = d[5:2];
    end
    assign o = s;
endmodule
