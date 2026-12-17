module union_constant_member_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    localparam u_t U = '0;
    assign result = {8'b0, U.hl};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
