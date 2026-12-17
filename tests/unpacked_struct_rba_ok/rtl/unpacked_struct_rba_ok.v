// Unpacked structs with every member assigned (in different orders) and then read through a
// bit-stream cast, ==, and ?:, also from a static function: no read-before-assigned error.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef logic [11:0] u12_t;

module unpacked_struct_rba_ok (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        en,
    input  wire [7:0]  a,
    input  wire [3:0]  b,
    output reg  [11:0] o_cast,
    output reg         o_eq,
    output reg  [11:0] o_tern,
    output reg  [11:0] o_func,
    output reg  [7:0]  o_part
);
    pair_t p, q;
    always_comb begin
        p.x = a;
        p.y = b;
        q.y = ~b;
        q.x = ~a;
    end

    // Reading an assigned member while another is still unassigned is legal.
    pair_t m;
    logic [7:0] w_part;
    always_comb begin
        m.x = a;
        w_part = m.x ^ 8'h01;
        m.y = b;
    end

    function static u12_t f(input logic [7:0] v, input logic [3:0] w);
        pair_t t;
        t.y = w;
        t.x = v;
`ifdef VERILATOR
        return {t.x, t.y};
`else
        return u12_t'(t);
`endif
    endfunction

    logic [11:0] w_cast, w_tern;
    logic        w_eq;
`ifdef VERILATOR
    assign w_cast = {p.x, p.y};
    assign w_eq   = (en ? {p.x, p.y} : {q.x, q.y}) == {p.x, p.y};
    assign w_tern = en ? {p.x, p.y} : {q.x, q.y};
`else
    assign w_cast = u12_t'(p);
    assign w_eq   = (en ? p : q) == p;
    assign w_tern = u12_t'(en ? p : q);
`endif

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_cast <= 12'h0;
            o_tern <= 12'h0;
        end else begin
            o_cast <= w_cast;
            o_tern <= w_tern;
        end
    end
    always_ff @(posedge clk) begin
        o_eq   <= w_eq;
        o_func <= f(a, b);
        o_part <= w_part;
    end
endmodule
