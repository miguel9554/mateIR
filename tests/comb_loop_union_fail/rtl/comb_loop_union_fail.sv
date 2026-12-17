module comb_loop_union_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    typedef struct packed { logic [7:0] hi, lo; } halves_t;
    typedef union packed { logic [15:0] raw; halves_t halves; } word_t;
    word_t u;
    always_comb u.halves.hi = d;
    always_comb u.halves.lo = u.halves.hi + 8'd1;
    wire [15:0] o = u.raw;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;
    always_ff @(posedge clk) q_plain <= o;
endmodule
