/* verilator lint_off ASCRANGE */
// Writes through a select that follows a range/indexed part select keep the original index range.
module packed_chain_select_write (
    input wire clk,
    input wire rst_n,
    input wire [39:0] in,
    output reg [31:0] r_rng,    // v3[2:1][1] = x  -> element 1
    output reg [31:0] r_asc,    // va[1:2][2] = x  -> element 2
    output reg [31:0] r_asg,    // continuous assign through a chained select
    output reg [31:0] r_free    // no async reset
);
    logic [3:0][7:0] v3;
    logic [0:3][7:0] va;
    logic [3:0][7:0] vs;

    always_comb begin
        v3 = in[31:0];
        v3[2:1][1] = in[39:32];
        va = in[31:0];
        va[1:2][2] = in[39:32];
    end

    assign vs[3:2][3] = in[39:32];
    assign vs[3:2][2] = in[7:0];
    assign vs[1:0] = in[23:8];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rng <= 32'd0;
            r_asc <= 32'd0;
            r_asg <= 32'd0;
        end else begin
            r_rng <= v3;
            r_asc <= va;
            r_asg <= vs;
        end
    end

    always_ff @(posedge clk) begin
        r_free <= v3 ^ va;
    end
endmodule
