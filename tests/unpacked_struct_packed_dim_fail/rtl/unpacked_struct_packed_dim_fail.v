typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

module unpacked_struct_packed_dim_fail (
    input wire clk,
    input wire rst_n
);
    pair_t [1:0] s;
endmodule
