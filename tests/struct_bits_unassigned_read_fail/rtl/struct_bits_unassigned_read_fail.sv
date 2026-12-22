module struct_bits_unassigned_read_fail (input logic [7:0] d, output logic [2:0] q, output logic [7:0] o);
    typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
    w_t w;
    logic [2:0] r;
    always_comb begin
        w.a = d[2:0];
        w[1:0] = d[4:3];
        r = w[6:4];
        w.b = d[7:5];
    end
    assign q = r;
    assign o = w;
endmodule
