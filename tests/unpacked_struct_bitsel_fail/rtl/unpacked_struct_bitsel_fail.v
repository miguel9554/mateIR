typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

module unpacked_struct_bitsel_fail (
    input wire clk,
    input wire rst_n
);
    pair_t s;
    logic o;
    assign o = s[0];
endmodule
