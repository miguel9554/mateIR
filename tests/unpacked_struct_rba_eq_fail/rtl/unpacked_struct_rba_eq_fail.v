// == between unpacked structs where member y of one is not yet assigned in the block.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef logic [11:0] u12_t;

module unpacked_struct_rba_eq_fail (
    input wire clk,
    input wire rst_n,
    input wire en,
    input wire [7:0] a,
    output reg o
);
    pair_t p, q;
    logic r;
    always_comb begin
        p.x = a; p.y = 4'h1;
        q.x = a;
        r = (p == q);
        q.y = 4'h1;
    end
    always_ff @(posedge clk) o <= r;
endmodule
