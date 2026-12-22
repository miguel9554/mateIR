typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
module ch_ident (input w_t p, output w_t r);
    assign r = w_t'(~p);
endmodule
module ch_copy (input logic [7:0] p [2], output logic [7:0] r [2]);
    assign r[0] = ~p[0];
    assign r[1] = p[1] ^ 8'h5a;
endmodule
module struct_array_range_values (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [127:0] q,
    output logic [127:0] plain_q
);
    logic [127:0] o;
    w_t [3:0] sa;
    w_t [1:0] r, r2, cr, lhs;
    w_t [3:2] hi;
    w_t one, one2, sel;
    logic [1:0][3:0] pk;
    logic [7:0] v, w;
    logic [7:0] mem [4];
    logic [7:0] rr [2];
    w_t um [4];
    w_t uc [2];

    function automatic logic [7:0] invert(input w_t x);
        return ~x;
    endfunction

    assign sa = d;
    assign v = d[7:0];
    assign w = d[15:8];

    always_comb begin
        mem[0] = d[7:0];
        mem[1] = d[15:8];
        mem[2] = d[23:16];
        mem[3] = d[31:24];
        um[0] = d[7:0];
        um[1] = d[15:8];
        um[2] = d[23:16];
        um[3] = d[31:24];
        uc = um[2:3];
        r = d[17] ? sa[2:1] : sa[1:0];
        hi = d[16] ? sa[1:0] : r;
        r2 = sa[1+:2];
        one = sa[2:2];
        sel = d[19] ? sa[1:1] : one;
        lhs[1:1] = d[18] ? sa[3:3] : one;
        lhs[0:0] = one;
        pk = d[16] ? v[7:0] : w[7:0];
        cr = d[20] ? sa[3:2] : sa[2:1];
    end

    ch_ident u_one (.p(sa[2:2]), .r(one2));
    ch_copy u_mem (.p(mem[1:2]), .r(rr));

    assign o[63:0] = 64'({r, hi, r2, one}) ^ 64'({one2, lhs, sel, cr});
    assign o[127:64] = 64'({uc[1], uc[0], invert(sa[3:3]), rr[1], rr[0]})
                     ^ 64'({d[18] ? v[2:1] : w[1:0], pk});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
