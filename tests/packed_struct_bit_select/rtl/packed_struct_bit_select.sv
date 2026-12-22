typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
typedef union packed { logic [7:0] raw; w_t s; } u_t;
/* verilator lint_off ASCRANGE */
module packed_struct_bit_select (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [127:0] q,
    output logic [127:0] plain_q
);
    logic [127:0] o;
    w_t s, back;
    n_t n;
    w_t x [2];
    logic [1:0][7:0] pk;
    logic [0:1][4:7] pk_asc;
    w_t [1:0] sa;
    w_t [5:2] nz;
    w_t [2:3] ascs;
    u_t u;
    logic [0:7] asc;
    logic [11:4] off;
    w_t feed;

    always_comb begin
        // Constant ranges crossing two and three fields of a whole packed struct.
        s = d[7:0];
        s[3:0] = d[11:8];
        s[4+:2] = d[13:12];
        // Nested struct: across both levels.
        n = d[15:0];
        n[9:6] = d[19:16];
        n.h[2] = d[20];
        n.h[6-:3] = d[23:21];
        // Struct elements of unpacked and packed arrays, with unrolled indices.
        for (int i = 0; i < 2; i++) begin
            x[i] = d[8*i +: 8];
            x[i][0] = d[24+i];
            x[i][5:2] = d[31:28];
        end
        sa = d[15:0];
        sa[1][3:0] = d[31:28];
        sa[0][7] = d[27];
        pk = d[31:16];
        pk[1][3:0] = d[3:0];
    end

    // Ascending dimensions, non-zero bases and unions.
    always_comb begin
        u = d[7:0];
        u.s[3:0] = d[11:8];
        u.raw[7-:2] = d[13:12];
        asc = d[7:0];
        asc[2:5] = d[11:8];
        asc[6+:2] = d[13:12];
        off = d[15:8];
        off[7:6] = d[17:16];
        off[11-:3] = d[20:18];
        nz = d;
        nz[3][5:2] = d[3:0];
        nz[5:4] = d[31:16];
        ascs = d[15:0];
        ascs[2:2] = d[23:16];
        ascs[3][0] = d[24];
        pk_asc = d[7:0];
        pk_asc[1][5:6] = d[9:8];
        // A read of only the assigned bits of a partly written struct.
        back.a = d[2:0];
        back.b[2] = d[3];
        feed = {5'b0, back[7:5]};
        back.b[1:0] = d[5:4];
        back.c = d[7:6];
    end

    assign o[63:0] = {s, n, x[1], x[0], sa[1][5:2], s[6:1], n[12+:4], n.h[4], sa[0][3:0], 5'b0};
    assign o[127:64] = 64'({u, asc, off, nz[5][7:1], ascs, pk_asc, asc[1:4], off[10:7]})
                     ^ 64'({pk, nz[4:3]}) ^ 64'({u.s[6:1], u.raw[5:2], back, feed, nz[2]});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
