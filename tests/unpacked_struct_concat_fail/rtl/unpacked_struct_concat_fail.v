typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

module unpacked_struct_concat_fail (
    input wire clk,
    input wire rst_n
);
    pair_t s;
    logic [12:0] o;
    assign o = {s, 1'b0};
endmodule
