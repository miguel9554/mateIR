/* verilator lint_off WIDTHEXPAND */
// Bit-select and part-select results are unsigned (IEEE 1800-2023 §11.8.1), so >>> on them is
// a logical shift even when the base is signed.
module packed_chain_select_signed_read (
    input wire clk,
    input wire rst_n,
    input wire [95:0] in,
    output reg [7:0] r_x,      // x[7:4] >>> 1
    output reg [15:0] r_rng,   // m[3:2] >>> 1
    output reg [7:0] r_elem,   // m[3] >>> 1
    output reg [7:0] r_free    // no async reset: x[j+:4] >>> 1
);
    wire signed [7:0] x = in[7:0];
    wire signed [3:0][7:0] m = in[39:8];
    wire [2:0] j = (in[42:40] > 3'd4) ? 3'd4 : in[42:40];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_x <= 8'd0;
            r_rng <= 16'd0;
            r_elem <= 8'd0;
        end else begin
            r_x <= x[7:4] >>> 1;
            r_rng <= m[3:2] >>> 1;
            r_elem <= m[3] >>> 1;
        end
    end

    always_ff @(posedge clk) begin
        r_free <= x[j+:4] >>> 1;
    end
endmodule
