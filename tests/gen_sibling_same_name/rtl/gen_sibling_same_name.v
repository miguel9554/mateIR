// Same-named wires in sibling named blocks, sibling for-generate loops and
// sibling if/else generate branches, each driven and read in its own block.
module gen_sibling_same_name #(
    parameter A = 1
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [7:0]  y_arst_o,
    output reg  [7:0]  y_o
);
    wire [7:0] s;
    wire [7:0] r;
    wire [7:0] q;

    if (1) begin : b1
        wire [3:0] t;
        assign t = a_i[3:0];
        assign s[3:0] = ~t;
    end
    if (1) begin : b2
        wire [3:0] t;
        assign t = b_i[3:0];
        assign s[7:4] = t ^ 4'h5;
    end

    for (genvar i = 0; i < 4; i = i + 1) begin : l1
        wire t;
        assign t = a_i[i] & b_i[i];
        assign r[i] = t;
    end
    for (genvar i = 0; i < 4; i = i + 1) begin : l2
        wire t;
        assign t = a_i[i+4] | b_i[i+4];
        assign r[i+4] = t;
    end

    if (A == 1) begin : c1
        wire [3:0] u;
        assign u = a_i[7:4] + b_i[3:0];
        assign q[3:0] = u;
    end else begin : c2
        wire [3:0] u;
        assign u = a_i[7:4] - b_i[3:0];
        assign q[3:0] = u;
    end
    if (A != 1) begin : d1
        wire [3:0] u;
        assign u = a_i[3:0] + b_i[7:4];
        assign q[7:4] = u;
    end else begin : d2
        wire [3:0] u;
        assign u = a_i[3:0] ^ b_i[7:4];
        assign q[7:4] = u;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 8'h00;
        else        y_arst_o <= s ^ r;
    end

    always @(posedge clk) begin
        y_o <= q ^ s;
    end
endmodule
