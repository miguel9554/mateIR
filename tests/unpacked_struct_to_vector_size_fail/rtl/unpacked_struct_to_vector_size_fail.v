package unpacked_struct_to_vector_size_fail_pkg;
    typedef logic [7:0] byte_t;
endpackage

typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

// A bit-stream cast from an unpacked struct needs a target of exactly its bit count (12), not 8.
module unpacked_struct_to_vector_size_fail (
    input wire clk,
    input wire rst_n,
    input wire [7:0] a,
    output wire [7:0] o
);
    pair_t q;
    assign q.x = a;
    assign q.y = a[3:0];
    assign o = unpacked_struct_to_vector_size_fail_pkg::byte_t'(q);
endmodule
