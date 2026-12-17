// A typedef alias of an unpacked struct: at file scope, in the module body, through a
// non-ANSI port of a submodule, and in a static function.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef logic [11:0] u12_t;

typedef pair_t pair_alias_t;

module unpacked_struct_alias_sub (a, b, s, r);
    input  logic [7:0]  a;
    input  logic [3:0]  b;
    input  pair_alias_t s;
    output pair_alias_t r;
    assign r.x = s.x ^ a;
    assign r.y = s.y + b;
endmodule

module unpacked_struct_alias_ok (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        en,
    input  wire [7:0]  a,
    input  wire [3:0]  b,
    output reg  [11:0] o_sub,
    output reg  [11:0] o_loc,
    output reg  [11:0] o_func
);
    typedef pair_alias_t local_t;

    local_t s, r;
    always_comb begin
        s.x = en ? a : ~a;
        s.y = b;
    end
    unpacked_struct_alias_sub u_sub (.a(a), .b(b), .s(s), .r(r));

    local_t l;
    assign l.x = a;
    assign l.y = ~b;

    function static pair_alias_t g(input pair_alias_t v);
        g.x = v.x + 8'h01;
        g.y = v.y;
    endfunction
    pair_alias_t gv;
    assign gv = g(l);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_sub <= 12'h0;
            o_loc <= 12'h0;
        end else begin
            o_sub <= {r.x, r.y};
            o_loc <= {l.x, l.y};
        end
    end
    always_ff @(posedge clk) o_func <= {gv.x, gv.y};
endmodule
