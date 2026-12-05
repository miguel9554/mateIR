// A generate-local signal shadows a module-level signal of a different width;
// both are read, inside and outside the generate block.
module lookup_genlocal_shadow (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    wire [7:0] shared;
    wire [7:0] inner_view;
    assign shared = a_i ^ b_i;

    for (genvar i = 0; i < 1; i = i + 1) begin : g_shadow
        wire [3:0] shared;
        assign shared = a_i[7:4] + b_i[3:0];
        assign inner_view = {shared, shared[1:0], shared[3:2]};
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {shared, inner_view};
    end

    always @(posedge clk) begin
        y_o <= {inner_view, shared[3:0], shared[7:4]};
    end
endmodule
