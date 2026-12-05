/* verilator lint_off ASCRANGE */
// A range select on a single-dimension vector is a part-select: flat [w-1:0], so a
// following select indexes from 0 of the slice.
module packed_chain_select_plain_read (
    input wire clk,
    input wire rst_n,
    input wire [95:0] in,
    output reg r_desc,     // x[7:4][1]   == x[5]
    output reg r_asc,      // y[2:5][1]   == y[4] (flat [3:0] holds y[2],y[3],y[4],y[5] from the MSB)
    output reg [1:0] r_two // x[7:4][2:1] == x[6:5]
);
    wire [7:0] x = in[7:0];
    wire [0:7] y = in[15:8];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_desc <= 1'b0;
            r_asc <= 1'b0;
            r_two <= 2'd0;
        end else begin
            r_desc <= x[7:4][1];
            r_asc <= y[2:5][1];
            r_two <= x[7:4][2:1];
        end
    end
endmodule
