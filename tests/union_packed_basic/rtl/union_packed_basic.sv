module union_packed_basic(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    u_t u, reverse;
    always_comb begin
        u.raw = d;
        reverse.hl.hi = d[3:0];
        reverse.hl.lo = d[7:4];
        result = {reverse.raw, u.hl.lo, u.hl.hi};
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
