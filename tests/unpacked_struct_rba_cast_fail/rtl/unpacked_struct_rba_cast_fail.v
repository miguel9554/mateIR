// Member y of an unpacked struct is read through a bit-stream cast before the block assigns it.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef logic [11:0] u12_t;

module unpacked_struct_rba_cast_fail (
    input wire clk,
    input wire rst_n,
    input wire en,
    input wire [7:0] a,
    output reg o
);
    pair_t p, q;
    logic r;
    always_comb begin
        p.x = a;
        q.x = a; q.y = 4'h1;
        r = (u12_t'(p) == 12'h5A9);
        p.y = 4'h1;
    end
    always_ff @(posedge clk) o <= r;
endmodule
