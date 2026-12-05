/* verilator lint_off ASCRANGE */
// Static range / indexed part selects on packed multi-dimensional values.
module packed_nd_select_read (
    input wire clk,
    input wire rst_n,
    input wire [95:0] in,
    output reg [31:0] r_outer,      // v2[1:0]
    output reg [63:0] r_outer3,     // v3[2:1]
    output reg [15:0] r_mid,        // v3[1][1:0]
    output reg [7:0] r_up,          // v2[1][0+:8]
    output reg [7:0] r_down,        // v2[1][15-:8]
    output reg [63:0] r_up_outer,   // v3[0+:2]
    output reg [63:0] r_down_outer, // v3[2-:2]
    output reg [15:0] r_off_rng,    // [5:2][7:0] v4[4:3]
    output reg [15:0] r_off_up,     // v4[3+:2]
    output reg [15:0] r_off_down,   // v4[5-:2]
    output reg [31:0] r_asc_outer,  // [0:1][0:15] v5[0:1]
    output reg [7:0] r_asc_up,      // v5[1][0+:8]
    output reg [3:0] r_asc_down,    // v5[0][15-:4]
    output reg [2:0] r_asc_vec_up,  // [0:7] v6[2+:3]
    output reg [2:0] r_asc_vec_dn,  // v6[5-:3]
    output reg [2:0] r_asc_vec_rng, // v6[2:4]
    output reg [15:0] r_chain,      // v3[2][3:2]
    output reg [3:0] r_free         // no async reset
);
    wire [1:0][15:0] v2 = in[31:0];
    wire [2:0][3:0][7:0] v3 = in;
    wire [5:2][7:0] v4 = in[63:32];
    wire [0:1][0:15] v5 = in[95:64];
    wire [0:7] v6 = in[7:0] ^ in[15:8];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_outer <= 32'd0;
            r_outer3 <= 64'd0;
            r_mid <= 16'd0;
            r_up <= 8'd0;
            r_down <= 8'd0;
            r_up_outer <= 64'd0;
            r_down_outer <= 64'd0;
            r_off_rng <= 16'd0;
            r_off_up <= 16'd0;
            r_off_down <= 16'd0;
            r_asc_outer <= 32'd0;
            r_asc_up <= 8'd0;
            r_asc_down <= 4'd0;
            r_asc_vec_up <= 3'd0;
            r_asc_vec_dn <= 3'd0;
            r_asc_vec_rng <= 3'd0;
            r_chain <= 16'd0;
        end else begin
            r_outer <= v2[1:0];
            r_outer3 <= v3[2:1];
            r_mid <= v3[1][1:0];
            r_up <= v2[1][0+:8];
            r_down <= v2[1][15-:8];
            r_up_outer <= v3[0+:2];
            r_down_outer <= v3[2-:2];
            r_off_rng <= v4[4:3];
            r_off_up <= v4[3+:2];
            r_off_down <= v4[5-:2];
            r_asc_outer <= v5[0:1];
            r_asc_up <= v5[1][0+:8];
            r_asc_down <= v5[0][15-:4];
            r_asc_vec_up <= v6[2+:3];
            r_asc_vec_dn <= v6[5-:3];
            r_asc_vec_rng <= v6[2:4];
            r_chain <= v3[2][3:2];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= v3[2][1][3:0] ^ v2[1][3:0];
    end
endmodule
