package union_ports_pkg;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
endpackage
module union_ports_passthrough #(parameter type T = logic [7:0])(input T d, output T q);
    assign q = d;
endmodule
module union_ports_low(input union_ports_pkg::u_t d, output logic [3:0] q);
    assign q = d.hl.lo;
endmodule
module union_ports_func(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    import union_ports_pkg::*;
    u_t u;
    function automatic u_t update(input u_t arg, input logic [3:0] nibble);
        u_t tmp;
        tmp = arg;
        tmp.hl.hi = nibble;
        return tmp;
    endfunction
    union_ports_passthrough #(.T(u_t)) typed(.d(update(d, d[3:0])), .q(u));
    u_t split;
    union_ports_low low(.d(u), .q(split.hl.lo));
    assign split.hl.hi = u.hl.hi;
    assign result = {split.raw, u.raw};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
