module net_decl_initializer (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  a,
    input  wire [3:0]  b,
    output reg  [3:0]  q_rst,
    output reg  [3:0]  q,
    output wire [3:0]  y_direct,
    output wire [3:0]  y_chain,
    output wire [7:0]  y_ext,
    output wire [1:0]  y_trunc,
    output wire [3:0]  y_multi
);
    // initializer feeding flops (one async reset, one without)
    wire [3:0] nz = a ^ b;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_rst <= 4'd0;
        else        q_rst <= nz;
    end
    always @(posedge clk) q <= nz;

    // initializer feeding an output through a plain assign
    assign y_direct = nz;

    // initializer referencing another initialized wire
    wire [3:0] s1 = a & b;
    wire [3:0] s2 = s1 | {b[0], a[3:1]};
    assign y_chain = s2;

    // explicit extension and implicit truncation
    wire [7:0] ext = {4'b0, a};
    wire [1:0] trunc = a + b;
    assign y_ext = ext;
    assign y_trunc = trunc;

    // multiple declarators: m1 and m2 initialized, m3 driven by an assign
    wire [3:0] m1 = a, m2 = b, m3;
    assign m3 = m1 ^ m2 ^ s1;
    assign y_multi = m3;
endmodule
