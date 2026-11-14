// A generate-local flop is read from comb expressions in the same block.
module gen_local_flop_read (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    wire [7:0] seen;
    wire [7:0] seen2;

    for (genvar i = 0; i < 1; i = i + 1) begin : g_flop
        reg [7:0] r;
        wire [7:0] c;
        always @(posedge clk) r <= a_i + b_i;
        assign c = r ^ b_i;
        assign seen = c + r;
        assign seen2 = r - 8'd3;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {seen, seen2};
    end

    always @(posedge clk) begin
        y_o <= {seen2, seen};
    end
endmodule
