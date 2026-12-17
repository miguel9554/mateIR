module union_offsets(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain, r2, r3
);
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef struct packed { logic [3:0] pad; hl_t mid; logic [3:0] tail; } w_t;
    typedef union packed { logic [15:0] raw; w_t w; } v_t;
    typedef struct packed { v_t b; logic [7:0] a; } f_t;
    typedef union packed { logic [23:0] raw; f_t f; } o_t;
    typedef struct packed { logic [4:0] pre; o_t o; logic [2:0] post; } s_t;

    o_t o, oq;
    s_t s, sq;
    logic [15:0] res0, res1, res2, res3;

    // Blocking writes through two union levels, constant and dynamic selectors.
    always_comb begin
        o.raw = {d, ~d, d ^ 8'h5a};
        o.f.b.w.mid.hi = d[3:0];
        o.f.b.w.mid.lo[{1'b0, i[0]}] = d[4];
        o.f.b.w.tail[i] = d[5];
        o.f.a[d[7:5]] = d[6];
        o.f.b.raw[d[7:4]] = d[1];
        res0 = {o.f.b.w.mid.hi, o.f.b.w.mid.lo[{1'b0, i[1]}], o.f.a[d[7:5]], o.f.b.raw[d[3:0]],
                o.f.b.w.tail[2:0], o.f.b.w.pad[i], o.raw[{1'b0, d[7:4]} + 5'd1], o.f.b.w.tail[i[0] + 2'd2], i, o.f.b.w.tail[3]};
    end

    // The same through a struct that holds a union at a non-zero leaf.
    always_comb begin
        s.pre = d[4:0];
        s.post = d[7:5];
        s.o.raw = {~d, d, 8'h3c};
        s.o.f.b.w.mid.lo = d[7:4];
        s.o.f.b.w.tail[1] = d[0];
        s.o.f.b.w.pad[{1'b0, i[1]}] = d[2];
        s.o.f.a[3:1] = d[6:4];
        res1 = {s.pre, s.o.f.b.w.mid, s.o.f.a[7:5]} ^
               s.o.raw[23:8];
        res3 = {s.o.f.b.w.pad, s.o.f.a, s.o.f.b.w.tail};
    end

    // Nonblocking partial writes on union flops.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            oq <= '0;
            sq <= '0;
        end else begin
            oq.f.b.w.mid.hi <= d[3:0];
            if (d[7]) oq.f.b.w.tail[i] <= d[4];
            if (d[6]) oq.f.a[d[5:3]] <= d[2];
            if (d[5]) oq.f.b.w.pad <= d[7:4];
            sq.o.f.b.w.mid.lo <= d[7:4];
            if (d[4]) sq.o.f.b.w.tail[i] <= d[3];
            if (d[3]) sq.o.f.a <= ~d;
            if (d[2]) sq.pre <= d[4:0];
            if (d[1]) sq.o.f.b.raw[d[7:4]] <= d[0];
        end
    end
    assign res2 = oq.raw[23:8] ^ {oq.f.a, oq.f.b.w.tail, oq.f.b.w.mid.hi};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q <= '0; q_plain <= '0; r2 <= '0; r3 <= '0;
        end else begin
            q <= res0; q_plain <= res1; r2 <= res2 ^ {sq.pre, sq.o.raw[10:0]}; r3 <= res3 ^ sq.o.raw[23:8];
        end
endmodule
