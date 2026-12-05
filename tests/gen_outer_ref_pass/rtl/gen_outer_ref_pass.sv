// A generate-block localparam may use an outer name the block does not redeclare.
module gen_outer_ref_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    localparam int V = 3;
    generate
        if (1) begin : g
            localparam int K = V + 1;
            localparam int J = K + V;
            assign y = a + 8'(J);
        end
    endgenerate
endmodule
