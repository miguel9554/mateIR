/* verilator lint_off ASCRANGE */
module lhs_chain_select_forms (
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

    logic [3:0][7:0] v3; logic [0:3][7:0] va;
    logic [31:0] f; logic [31:0] g; logic [31:0] h; logic [31:0] w;
    reg [3:0][7:0] fv; reg [0:3][7:0] fa;
    always_comb begin
        // range slice keeps the original numbering; indexed part-select is flat
        v3 = in[31:0]; v3[2:1][1] = in[39:32]; v3[3-:2][2] = in[39];
        va = in[31:0]; va[1:2][2] = in[39:32];
        // part-select of a plain vector is flat: [7:4][1] is bit 5
        f = in[31:0]; f[7:4][1] = in[39];
        g = in[31:0]; g[2+:8][3:1] = in[38:36];
        // dynamic select as the last step of a chain
        h = in[31:0]; h[15:8][k] = in[39]; h[7:4][k2] = in[38];
        // several partial writes to one target
        w = 32'h0; w[3:0] = in[3:0]; w[7:4] = in[7:4]; w[8] = in[8]; w[31:24] = in[31:24];
        w[23:16] = in[23:16]; w[15:9] = in[15:9];
    end
    always_ff @(posedge clk) begin
        fv <= in[31:0]; fv[2:1][1] <= in[39:32]; fv[3-:2][2] <= in[39];
        fa <= in[31:0]; fa[1:2][2] <= in[39:32];
    end
    assign y = v3 ^ va ^ f ^ g ^ h ^ w ^ fv ^ fa;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r_rst <= 32'd0;
        else r_rst <= y;
    end
    always_ff @(posedge clk) r_free <= y ^ in[31:0];
endmodule
