// Dynamic element/bit selects with wide selectors (int, 32-bit logic): the MUX must
// have one arm per valid index, not per selector code. The TB keeps indices in range.
module dyn_select_wide_index (
    input wire clk,
    input wire rst_n,
    input wire [39:0] in,
    input wire [31:0] k_raw,
    input wire [31:0] u_raw,
    input wire [31:0] k1_raw,
    output reg [7:0] r_pk,      // p[k]  (int index, descending dim [3:0])
    output reg r_vk,            // v[k]  (int index, single bit)
    output reg [7:0] r_pu,      // pw[u] (32-bit logic index, 8 elements)
    output reg r_vu,            // v[u]
    output reg [7:0] r_pa,      // ascending [0:3] with int index
    output reg r_va,            // ascending [0:7] bit with int index
    output reg [7:0] r_po,      // offset dim [4:1] with int index (1..4)
    output reg r_free           // no async reset
);
    wire [3:0][7:0] p = in[31:0];
    wire [7:0] v = in[39:32];
    wire [7:0][7:0] pw = {in[31:0], ~in[31:0]};
    /* verilator lint_off ASCRANGE */
    wire [0:3][7:0] pa = in[31:0];
    wire [0:7] va = in[39:32];
    /* verilator lint_on ASCRANGE */
    wire [4:1][7:0] po = in[31:0];
    int k;
    int k1;
    wire [31:0] u = u_raw;
    assign k = k_raw;
    assign k1 = k1_raw;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_pk <= 8'd0;
            r_vk <= 1'b0;
            r_pu <= 8'd0;
            r_vu <= 1'b0;
            r_pa <= 8'd0;
            r_va <= 1'b0;
            r_po <= 8'd0;
        end else begin
            r_pk <= p[k];
            r_vk <= v[k];
            r_pu <= pw[u];
            r_vu <= v[u];
            r_pa <= pa[k];
            r_va <= va[k];
            r_po <= po[k1];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= v[u];
    end
endmodule
