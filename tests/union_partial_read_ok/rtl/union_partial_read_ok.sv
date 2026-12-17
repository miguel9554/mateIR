module union_partial_read_ok(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    u_t u;
    always_comb begin
        u.hl.lo = d[3:0];
        result = {12'b0, u.hl.lo};
        u.hl.hi = d[7:4];
        result[7:4] = u.hl.hi;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
