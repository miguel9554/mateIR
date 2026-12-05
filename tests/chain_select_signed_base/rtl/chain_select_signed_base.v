// Selects on a signed base are unsigned: >>> must shift in zeros.
module chain_select_signed_base (
    input wire clk,
    input wire rst_n,
    input wire [39:0] in,
    input wire [1:0] k,
    input wire [1:0] j_raw,
    output reg [7:0] r_rng,     // sv[2:1][2] >>> 1
    output reg [7:0] r_dyn,     // sv[k] >>> 1
    output reg [15:0] r_part,   // sv[j+:2] >>> 1
    output reg [3:0] r_plain,   // sp[7:4] >>> 1
    output reg [7:0] r_free     // no async reset
);
    wire signed [3:0][7:0] sv = in[31:0];
    wire signed [7:0] sp = in[39:32];
    wire [1:0] j = (j_raw == 2'd3) ? 2'd0 : j_raw;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rng <= 8'd0;
            r_dyn <= 8'd0;
            r_part <= 16'd0;
            r_plain <= 4'd0;
        end else begin
            r_rng <= sv[2:1][2] >>> 1;
            r_dyn <= sv[k] >>> 1;
            r_part <= sv[j+:2] >>> 1;
            r_plain <= sp[7:4] >>> 1;
        end
    end

    always_ff @(posedge clk) begin
        r_free <= sv[3:2][3] >>> 2;
    end
endmodule
