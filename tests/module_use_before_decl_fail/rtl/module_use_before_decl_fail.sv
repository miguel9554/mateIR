// A type used before its declaration in the same scope must not silently resolve to the $unit
// declaration (IEEE 1800-2023 6.20 / 23.9).
typedef struct packed { logic [3:0] f; } t_t;

module module_use_before_decl_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    localparam int K = $bits(t_t);
    typedef struct packed { logic [7:0] f; } t_t;
    assign y = a + 8'(K);
endmodule
