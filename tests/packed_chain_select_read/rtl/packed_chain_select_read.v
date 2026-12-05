/* verilator lint_off ASCRANGE */
// A select following a range/indexed part select keeps the original index range.
module packed_chain_select_read (
    input wire clk,
    input wire rst_n,
    input wire [95:0] in,
    output reg [7:0] r_rng,     // v3[2:1][1]   == v3[1]
    output reg [7:0] r_asc,     // va[1:2][2]   == va[2]
    output reg [3:0] r_bit,     // v3[2:1][1][7:4]
    output reg [7:0] r_off,     // [5:2][7:0] v4[4:3][4] == v4[4]
    output reg [7:0] r_free     // no async reset
);
    wire [3:0][7:0] v3 = in[31:0];
    wire [0:3][7:0] va = in[63:32];
    wire [5:2][7:0] v4 = in[95:64];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rng <= 8'd0;
            r_asc <= 8'd0;
            r_bit <= 4'd0;
            r_off <= 8'd0;
        end else begin
            r_rng <= v3[2:1][1];
            r_asc <= va[1:2][2];
            r_bit <= v3[2:1][1][7:4];
            r_off <= v4[4:3][4];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= v3[3:2][3] ^ va[2:3][3];
    end
endmodule
