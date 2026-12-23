module runtime_index_prefix_conflict_fail (
    input logic clk, rst_n, i, d,
    output logic q
);
    typedef struct packed { logic a, b; } word_t;
    word_t v [0:1];
    always_ff @(posedge clk) v[i].a <= d;
    always_ff @(posedge clk) v[0].b <= d;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 0;
        else q <= v[0].a;
endmodule
