module union_array(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    u_t [1:0] ua;
    u_t un[2];
    hl_t h;
    always_comb begin
        ua = {d, ~d};
        ua[1].hl.hi = d[3:0];
        un[0].raw = d;
        h = '{hi: d[3:0], lo: d[7:4]};
        un[1].hl = h;
        result = {ua[i[0]].raw, un[i[1]].hl.hi, un[1].hl.lo};
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
