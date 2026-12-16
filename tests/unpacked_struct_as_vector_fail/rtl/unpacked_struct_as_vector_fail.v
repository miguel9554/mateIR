typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

module unpacked_struct_as_vector_fail (
    input wire clk,
    input wire rst_n
);
    pair_t s;
    logic [11:0] o;
    assign o = s;
endmodule
