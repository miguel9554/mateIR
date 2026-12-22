typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
module csp_child #(parameter w_t [1:0] P = '0, parameter w_t Q = '0, parameter logic [15:0] R = 0) (
    output w_t a, output w_t b, output w_t [1:0] c);
    assign a = P[1];
    assign b = Q;
    assign c = P ^ R;
endmodule
module const_select_paths (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [127:0] q,
    output logic [127:0] plain_q
);
    logic [127:0] o;
    typedef struct packed { w_t f; logic [3:0][1:0] v; } m_t;
    typedef struct { logic [7:0] m [3:0]; } st_t;
    localparam m_t M = 16'hA7C3;
    localparam w_t [3:0] SA = 32'h12345678;
    localparam w_t S = 8'hA7;
    localparam logic [3:0] A = M.f[5:2];
    localparam logic [3:0] B = M[11:8];
    localparam logic [3:0] C = M.v[2:1];
    localparam logic [15:0] D = SA[2:1];
    localparam logic [15:0] E = SA[1+:2];
    localparam logic [2:0] F = SA[2][5-:3];
    localparam w_t G = SA[2:2];
    localparam logic [3:0] P = S[5:2];
    localparam logic Q = S[6];
    localparam logic [2:0] R = S[1+:3];

    // Packed struct bits written in procedural code.
    function automatic logic [7:0] bits(input logic [7:0] x);
        w_t t;
        n_t n;
        t = x;
        t[3:0] = x[7:4];
        t[6] = x[0];
        n = {x, x};
        n[9:6] = 4'h5;
        return t ^ n[11:4] ^ {4'b0, t[5-:4]};
    endfunction

    // Unpacked array slices.
    function automatic logic [31:0] slices(input logic [7:0] x);
        logic [7:0] mem [4];
        logic [7:0] cp [2];
        logic [7:0] dn [3:0];
        st_t s;
        mem[0] = x;
        mem[1] = x + 8'd1;
        mem[2] = x + 8'd2;
        mem[3] = x + 8'd3;
        cp = mem[1:2];
        mem[2:3] = cp;
        dn[2:1] = mem[0+:2];
        dn[3] = x;
        dn[0] = ~x;
        s.m = dn;
        s.m[1-:2] = dn[3-:2];
        cp = s.m[3:2];
        return {mem[3], mem[2], s.m[0], cp[1]} ^ {s.m[1], s.m[2], s.m[3], cp[0]};
    endfunction

    // Struct-array ranges.
    function automatic logic [31:0] ranges(input logic [31:0] x);
        w_t [3:0] s;
        s = x;
        s[2:1] = s[1:0];
        s[3][3:0] = 4'h9;
        s[0+:1] = 8'h3c;
        return s;
    endfunction

    // The simulator's constant folder rejects these calls: it gets the values as literals.
`ifdef VERILATOR
    localparam logic [31:0] H = 32'h02010000;
    localparam logic [31:0] H2 = 32'h0e0f0000;
    localparam logic [31:0] J = 32'hC9BABE3C;
`else
    localparam logic [31:0] H = slices(8'h10);
    localparam logic [31:0] H2 = slices(8'hc7);
    localparam logic [31:0] J = ranges(32'hCAFEBABE);
`endif
    localparam logic [7:0] K = bits(8'h3C);

    // Range constants as parameter overrides with other numbering.
    w_t x, y;
    w_t [1:0] z;
    csp_child #(.P(SA[2:1]), .Q(SA[3:3]), .R(SA[1+:2])) u (.a(x), .b(y), .c(z));

    assign o[63:0] = {A, B, C, D, E, F, G, 9'b0} ^ {H, J} ^ 64'({P, Q, R, K});
    assign o[127:64] = {H2, x, y, z} ^ 64'({bits(d[7:0]), slices(d[15:8]), ranges(d)});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
