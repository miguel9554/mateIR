typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

// A vector has no member structure: it cannot be assigned to an unpacked struct.
module unpacked_struct_from_vector_fail (
    input wire clk,
    input wire rst_n,
    input wire [11:0] a
);
    pair_t q;
    assign q = a;
endmodule
