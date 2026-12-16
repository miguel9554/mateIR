typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} other_t;

// == between two unpacked structs needs the same struct type.
module unpacked_struct_eq_type_fail (
    input wire clk,
    input wire rst_n,
    input wire [7:0] a
);
    pair_t  p;
    other_t q;
    logic   o;
    always_comb begin
        p.x = a; p.y = 4'h1;
        q.x = a; q.y = 4'h1;
    end
    assign o = (p == q);
endmodule
