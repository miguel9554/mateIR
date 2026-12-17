typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef struct packed {
    pair_t      p;
    logic       z;
} bad_t;

module unpacked_struct_in_packed_fail (
    input wire clk,
    input wire rst_n
);
    bad_t s;
endmodule
