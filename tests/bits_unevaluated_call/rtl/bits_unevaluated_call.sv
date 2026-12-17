// A call inside $bits is not evaluated (IEEE 1800-2023 20.6.2): the callee's writes to module
// variables, its output arguments and its reads of unassigned values have no effect.
module bits_unevaluated_call (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] bits_side,
    output logic [7:0] bits_out,
    output logic [7:0] bits_unassigned,
    output logic [7:0] bits_partial,
    output logic [7:0] bits_local,
    output logic [7:0] bits_ff,
    output logic [7:0] bits_scan,
    output logic [7:0] bits_st,
    output logic [7:0] bits_gen,
    output logic [7:0] bits_sf,
    output logic [7:0] ff_out,
    output logic [7:0] data_out
);
    logic [7:0] u, v, p, y, z;
    logic [7:0] w_side, w_out, w_unassigned, w_partial, w_local, w_scan, w_st;
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pair_t;
    pair_t s_c, s_f;

    // Writes the module variable u.
    function automatic logic [7:0] fside(input logic [7:0] a);
        u = a + 8'd1;
        return a;
    endfunction

    // Writes its output argument.
    function automatic logic [7:0] fout(input logic [7:0] a, output logic [7:0] o);
        o = a + 8'd3;
        return a;
    endfunction

    // Assigns only the low nibble of its return value.
    function automatic logic [7:0] fpart(input logic [7:0] a);
        fpart[3:0] = a[3:0];
    endfunction

    // $bits of a function local that is not assigned yet.
    function automatic logic [7:0] floc(input logic [7:0] a);
        logic [7:0] t, r;
        r = 8'($bits(t));
        t = a;
        return r + t;
    endfunction

    // Writes z, which the block below only reads.
    function automatic logic [7:0] fz(input logic [7:0] a);
        z = a + 8'd5;
        return a;
    endfunction

    // Output formal of struct and of vector type with a struct actual.
    function automatic logic [7:0] fst(input logic [7:0] a, output pair_t o);
        o = a;
        return a;
    endfunction
    function automatic logic [7:0] fvs(input logic [7:0] a, output logic [7:0] o);
        o = a + 8'd1;
        return a;
    endfunction

    // The struct actual is assigned after the calls.
    always_comb begin
        w_st = 8'($bits(fst(d, s_c))) + 8'($bits(fvs(d, s_c)));
        s_c = d;
    end

    // A variable of a generate scope as the actual.
    logic [7:0] w_gen;
    if (1) begin : g_scope
        logic [7:0] g;
        always_comb begin
            w_gen = 8'($bits(fout(d, g)));
            g = d;
            w_gen = w_gen + g;
        end
    end

    always_comb begin
        u = d;
        // Arguments v and p are not assigned yet; fside must not overwrite u.
        w_side       = 8'($bits(fside(v)));
        w_out        = 8'($bits(fout(d, p)));
        w_unassigned = 8'($bits(fside(v ^ p)));
        w_partial    = 8'($bits(fpart(v)));
        w_local      = floc(d);
        v = d ^ 8'h3c;
        p = d ^ 8'h0f;
    end

    // The only write of z in this block would be inside $bits: it is not a block write, so
    // reading z (assigned by the always_ff below) is not a read before assigned.
    always_comb begin
        y = z;
        w_scan = 8'($bits(fz(d)));
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            bits_side       <= 8'd0;
            bits_out        <= 8'd0;
            bits_unassigned <= 8'd0;
            bits_partial    <= 8'd0;
            bits_local      <= 8'd0;
            bits_scan       <= 8'd0;
            bits_st         <= 8'd0;
            bits_gen        <= 8'd0;
            z               <= 8'd0;
        end else begin
            bits_side       <= w_side;
            bits_out        <= w_out;
            bits_unassigned <= w_unassigned;
            bits_partial    <= w_partial;
            bits_local      <= w_local;
            bits_scan       <= w_scan ^ y;
            bits_st         <= w_st ^ s_c;
            bits_gen        <= w_gen;
            z               <= d;
        end
    end

    // Sequential block: the output argument t of the call inside $bits keeps its value d.
    always_ff @(posedge clk) begin
        automatic logic [7:0] t, n;
        t = d;
        s_f <= d;
        bits_sf <= 8'($bits(fst(d, s_f))) + 8'($bits(fvs(d, s_f))) + s_f;
        bits_ff <= 8'($bits(fout(d ^ 8'h55, t))) + 8'($bits(n));
        n = d;
        ff_out  <= t ^ n;
        data_out <= u ^ v ^ p;
    end
endmodule
