typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef struct {
    pair_t p;
    logic  z;
} outer_t;

// An explicit item for an unpacked struct member must be a value of that type; only default: descends.
module unpacked_struct_default_item_fail (
    input wire clk,
    input wire rst_n,
    input wire [11:0] a
);
    outer_t q;
    assign q = '{p: a, z: 1'b0};
endmodule
