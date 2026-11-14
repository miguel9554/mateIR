// Regression guard for multi-driver checking across generate iterations:
// distinct bits per iteration, and per-iteration local wires, are legal.
module gen_iter_distinct_drivers (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  a_i,
    input  wire [3:0]  b_i,
    output reg  [3:0]  y_arst_o,
    output reg  [3:0]  y_o
);
    wire [3:0] w;
    wire [3:0] v;

    for (genvar i = 0; i < 4; i = i + 1) begin : g
        wire t;
        assign t = a_i[i] & b_i[i];
        assign w[i] = a_i[i] ^ b_i[i];
        assign v[i] = t;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 4'h0;
        else        y_arst_o <= w;
    end

    always @(posedge clk) begin
        y_o <= v ^ w;
    end
endmodule
