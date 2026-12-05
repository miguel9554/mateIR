/* verilator lint_off ASCRANGE */
// Indexed part-selects (+:/-:) give a flat [w-1:0] vector, so a following select is a
// bit select; a range slice of a plain vector keeps its numbering (x[7:4][5] == x[5]).
module packed_chain_select_indexed_read (
    input wire clk,
    input wire rst_n,
    input wire [95:0] in,
    output reg r_dn,        // v3[3-:2][2]
    output reg r_up,        // va[1+:2][2]
    output reg r_dyn,       // v3[i+:2][k]
    output reg r_dyn_asc,   // va[i+:2][k]
    output reg r_dyn_plain, // x[j+:4][1]
    output reg r_free       // no async reset
);
    wire [3:0][7:0] v3 = in[31:0];
    wire [0:3][7:0] va = in[63:32];
    wire [7:0] x = in[71:64];

    // Windows of 2 elements stay inside [0:3]; 4-bit windows stay inside the 8-bit vector.
    wire [1:0] i = (in[73:72] == 2'd3) ? 2'd2 : in[73:72];
    wire [3:0] k = in[79:76];
    wire [2:0] j = (in[82:80] > 3'd4) ? 3'd4 : in[82:80];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_dn <= 1'b0;
            r_up <= 1'b0;
            r_dyn <= 1'b0;
            r_dyn_asc <= 1'b0;
            r_dyn_plain <= 1'b0;
        end else begin
            r_dn <= v3[3-:2][2];
            r_up <= va[1+:2][2];
            r_dyn <= v3[i+:2][k];
            r_dyn_asc <= va[i+:2][k];
            r_dyn_plain <= x[j+:4][1];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= v3[2-:2][9] ^ va[2+:2][9];
    end
endmodule
