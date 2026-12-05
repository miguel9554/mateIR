/* verilator lint_off ASCRANGE */
module lhs_struct_member_select (
    input wire clk,
    input wire rst_n,
    input wire [39:0] in,
    output reg [31:0] r_rst,
    output reg [31:0] r_free
);
    wire [2:0] k = in[34:32];
    wire [1:0] k2 = in[33:32];
    wire [2:0] k3 = in[36:34];
    logic [31:0] y;

    typedef struct packed { logic [7:0] a; logic [15:0] b; logic [7:0] c; } s_t;
    s_t s; reg [7:0] m [0:3]; logic [7:0] mc [0:3]; logic [3:0][3:0] n [0:1];
    always_comb begin
        s = in[31:0]; s.b[3:0] = in[39:36]; s.b[15] = in[35]; s.c[k] = in[34]; s.a[2+:3] = in[2:0];
        mc[0] = in[7:0]; mc[1] = in[15:8]; mc[2] = in[23:16]; mc[3] = in[31:24];
        mc[1][3:0] = in[39:36]; mc[2][k] = in[39]; mc[3][4+:3] = in[2:0]; mc[0][7:6] = in[34:33];
        n[0] = in[15:0]; n[1] = in[31:16]; n[1][2][1] = in[39]; n[0][1:0][1] = in[39:36];
    end
    always_ff @(posedge clk) begin
        m[0][3:0] <= in[3:0]; m[0][7:4] <= in[7:4]; m[1] <= in[15:8]; m[1][k] <= in[39];
        m[2] <= in[23:16]; m[3] <= in[31:24];
    end
    assign y = s ^ {mc[3], mc[2], mc[1], mc[0]} ^ {n[1], n[0]} ^ {m[3], m[2], m[1], m[0]};

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r_rst <= 32'd0;
        else r_rst <= y;
    end
    always_ff @(posedge clk) r_free <= y ^ in[31:0];
endmodule
