module struct_bits_unassigned_cross_fail (input logic [7:0] d, output logic [3:0] q, output logic [7:0] o);
    typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
    w_t w;
    always_comb begin
        w[7:3] = d[7:3];
        q = w[5:2];
        w[2:0] = d[2:0];
    end
    assign o = w;
endmodule
