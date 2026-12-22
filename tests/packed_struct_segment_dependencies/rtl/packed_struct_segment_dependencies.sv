module packed_struct_segment_dependencies (
    input logic clk, rst_n, input logic [31:0] d,
    output logic [15:0] q, plain_q
);
    typedef struct packed { logic [2:0] a, b; logic [1:0] c; } word_t;
    word_t w, v;
    assign w.a = d[2:0];
    assign w[4:0] = w[7:3];
    assign v.a = d[5:3];
    assign {v.b, v.c} = {v.a, v.b[2:1]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {w, v};
    always_ff @(posedge clk) plain_q <= {v, w};
endmodule
