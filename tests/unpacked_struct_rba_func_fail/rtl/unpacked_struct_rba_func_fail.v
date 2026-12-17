// A static function's local unpacked struct, member y never assigned, read through a cast.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef logic [11:0] u12_t;

module unpacked_struct_rba_func_fail (
    input wire clk,
    input wire rst_n,
    input wire en,
    input wire [7:0] a,
    output reg o
);
    function static u12_t f(input logic [7:0] v);
        pair_t t;
        t.x = v;
        return u12_t'(t);
    endfunction
    always_ff @(posedge clk) o <= (f(a) == 12'h5A9);
endmodule
