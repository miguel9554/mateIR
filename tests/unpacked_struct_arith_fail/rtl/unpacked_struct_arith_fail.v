typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

module unpacked_struct_arith_fail (
    input wire clk,
    input wire rst_n
);
    pair_t s;
    logic [11:0] o;
    assign o = s + 12'd1;
endmodule
