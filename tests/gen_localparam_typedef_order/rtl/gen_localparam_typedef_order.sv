// Generate-block typedefs and localparams are declared in source order: the typedef sees the
// block's own W (declared before it), not the module's.
module gen_localparam_typedef_order (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    localparam int W = 8;
    generate
        if (1) begin : g
            localparam int W = 4;
            typedef struct packed { logic [W-1:0] f; } t_t;
            localparam int K = W + 1;
            t_t s;
            assign s = a[W-1:0];
            assign y = {4'b0, s.f} + 8'(K);
        end
    endgenerate
endmodule
