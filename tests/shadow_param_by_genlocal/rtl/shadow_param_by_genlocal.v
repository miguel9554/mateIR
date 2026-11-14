// A generate-local signal named like a module parameter hides the parameter
// inside its block (IEEE 1800-2023 23.9); outside the block the parameter wins.
module shadow_param_by_genlocal #(
    parameter W = 3
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    wire [7:0] outer;
    wire [7:0] inner;
    assign outer = a_i + W;

    for (genvar i = 0; i < 1; i = i + 1) begin : g_shadow
        wire [7:0] W;
        assign W = a_i ^ b_i;
        assign inner = W + 8'd1;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {outer, inner};
    end

    always @(posedge clk) begin
        y_o <= {inner, outer};
    end
endmodule
