module struct_bits_oob_fail (input logic [7:0] d, output logic [7:0] o);
    typedef struct packed { logic [3:0] a; logic [3:0] b; } w_t;
    w_t s;
    always_comb begin
        s = d;
        s[8] = d[0];
    end
    assign o = s;
endmodule
