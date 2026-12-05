/* verilator lint_off ASCRANGE */
module lhs_dynamic_select_forms (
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

    logic [7:0] v; logic [0:7] a; logic [11:4] o; logic [3:0][0:0] e;
    logic [5:0] u; reg [5:0] fl;
    logic [31:0] p; logic [39:8] q; logic [31:0] pd; logic [39:8] qd;
    always_comb begin
        v = in[7:0]; v[k] = in[39];
        a = in[15:8]; a[k] = in[38];
        o = in[23:16]; o[k+4] = in[37];
        e = in[27:24]; e[k2] = in[36];
        // k can exceed the 6-bit range: a write out of range is ignored
        u = in[5:0]; u[k] = in[39];
        p = in[31:0]; p[{k,2'b0}+:4] = in[39:36];
        q = in[31:0]; q[{k,2'b0}+8+:4] = in[39:36];
        pd = in[31:0]; pd[{k,2'b1}+3-:4] = in[39:36];
        qd = in[31:0]; qd[{k,2'b1}+8+3-:4] = in[39:36];
    end
    always_ff @(posedge clk) begin
        fl <= in[11:6]; fl[k] <= in[38];
    end
    assign y = {4'b0, e, o, a, v} ^ {20'b0, u, fl} ^ p ^ q[39:8] ^ pd ^ qd[39:8];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r_rst <= 32'd0;
        else r_rst <= y;
    end
    always_ff @(posedge clk) r_free <= y ^ in[31:0];
endmodule
