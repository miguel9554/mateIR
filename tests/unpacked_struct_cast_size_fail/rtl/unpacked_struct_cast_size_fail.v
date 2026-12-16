typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

// A bit-stream cast to an unpacked struct needs exactly the struct's bit count (12), not 8.
module unpacked_struct_cast_size_fail (
    input wire clk,
    input wire rst_n,
    input wire [7:0] a
);
    pair_t q;
    assign q = pair_t'(a);
endmodule
