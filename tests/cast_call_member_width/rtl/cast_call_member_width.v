/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
package cast_call_member_width_pkg;
    typedef logic [2:0] index_t;
    typedef struct packed { int unsigned a; } inner_t;
    typedef struct packed { int unsigned XLEN; inner_t b; } cfg_t;
endpackage

module cast_call_member_width (
    input logic clk,
    input logic rst_n,
    input logic [7:0] a,
    input logic [7:0] b,
    input logic signed [1:0] s,
    output logic [39:0] truncated,
    output logic [39:0] extended,
    output logic [8:0] sum,
    output logic [2:0] generated,
    output logic indexed,
    output logic [7:0] overridden
);
    import cast_call_member_width_pkg::*;
    localparam index_t INDEX = 3'd7;
    localparam cfg_t P = '{XLEN: 5, b: '{a: 6}};

    function automatic int f(input int n);
        return n + 1;
    endfunction

    function automatic int formal_bits(input logic [2:0] n);
        return $bits(n)'(32'd15);
    endfunction

    localparam logic [39:0] TRUNCATED = {
        8'($clog2(16)'(8'hFF)), 8'($bits(INDEX)'(8'hFF)),
        8'(f(3)'(8'hFF)), 8'(P.XLEN'(8'hFF)), 8'(P.b.a'(8'hFF))
    };
    localparam logic [39:0] EXTENDED = {
        8'($clog2(16)'(-2'sd1)), 8'($bits(INDEX)'(-2'sd1)),
        8'(f(3)'(-2'sd1)), 8'(P.XLEN'(-2'sd1)), 8'(P.b.a'(-2'sd1))
    };
    localparam logic [8:0] CARRY = $clog2(512)'(8'hFF + 8'hFF);
    localparam int FORMAL_BITS = formal_bits(0);
    if (TRUNCATED != 40'h0F_07_0F_1F_3F) $fatal(1, "truncation");
    if (EXTENDED != 40'hFF_FF_FF_FF_FF) $fatal(1, "signed extension");
    if (CARRY != 9'h1FE) $fatal(1, "carry");
    if (FORMAL_BITS != 7) $fatal(1, "$bits of an unevaluated formal");

    wire [2:0] lanes;
    for (genvar i = 0; i < f(2)'(11); i++) begin : g_lanes
        localparam int SEED = i + 2;
        localparam int MASK = f(i)'(SEED);
        assign lanes[i] = (MASK != 0) ^ (f(SEED)'(a[i] ^ b[i]) != 0);
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            truncated <= '0;
            extended <= '0;
            sum <= '0;
        end else begin
            truncated <= {
                8'($clog2(16)'(a)), 8'($bits(INDEX)'(a)),
                8'(f(3)'(a)), 8'(P.XLEN'(a)), 8'(P.b.a'(a))
            };
            extended <= {
                8'($clog2(16)'(s)), 8'($bits(INDEX)'(s)),
                8'(f(3)'(s)), 8'(P.XLEN'(s)), 8'(P.b.a'(s))
            };
            sum <= $clog2(512)'(a + b);
        end
    end

    always_ff @(posedge clk) begin
        generated <= lanes;
        indexed <= b[$bits(INDEX)'(a)];
    end

    cast_call_member_width_child #(.CFG(P)) u_child (
        .clk(clk), .a(a), .q(overridden)
    );
endmodule

module cast_call_member_width_child #(
    parameter cast_call_member_width_pkg::cfg_t CFG = '{XLEN: 2, b: '{a: 3}}
) (
    input logic clk,
    input logic [7:0] a,
    output logic [7:0] q
);
    localparam int WIDTH = $bits(CFG.XLEN'(8'hFF));
    always_ff @(posedge clk) q <= WIDTH'(CFG.XLEN'(a));
endmodule
