// Static and dynamic selects on the LHS of packed multi-dimensional flops.
module packed_nd_select_write (
    input wire clk,
    input wire rst_n,
    input wire [31:0] a,
    input wire [31:0] w,
    input wire [3:0] idx,
    output wire [31:0] o_up_hi,     // q2[1][0+:8]
    output wire [31:0] o_down_hi,   // q2[1][15-:8]
    output wire [31:0] o_two,       // q2[1][0+:8] and q2[0][0+:8]
    output wire [95:0] o_3d,        // q3[2][1][3:0], q3[1][0+:2], q3[0][3-:2]
    output wire [3:0] o_off,        // [5:2] q[3+:2]
    output wire [31:0] o_off_outer, // [5:2][7:0] q[4:3]
    output wire [7:0] o_asc,        // [0:7] with +: and -:
    output wire [7:0] o_asc_dn,
    output wire [31:0] o_asc2,      // [0:1][0:15]
    output wire [31:0] o_dyn,       // q2[1][idx], q2[0][idx]
    output wire [31:0] o_free       // flop without async reset
);
    logic [1:0][15:0] q_up, q_down, q_two;
    logic [2:0][3:0][7:0] q_3d;
    logic [5:2] q_off;
    logic [5:2][7:0] q_off_outer;
    /* verilator lint_off ASCRANGE */
    logic [0:7] q_asc, q_asc_dn;
    logic [0:1][0:15] q_asc2;
    /* verilator lint_on ASCRANGE */
    logic [1:0][15:0] q_dyn;
    logic [1:0][15:0] q_free;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            q_up <= 32'd0;
            q_down <= 32'd0;
            q_two <= 32'd0;
            q_3d <= 96'd0;
            q_off <= 4'd0;
            q_off_outer <= 32'd0;
            q_asc <= 8'd0;
            q_asc_dn <= 8'd0;
            q_asc2 <= 32'd0;
            q_dyn <= 32'd0;
        end else begin
            q_up <= w;
            q_up[1][0+:8] <= a[7:0];

            q_down <= w;
            q_down[1][15-:8] <= a[15:8];

            q_two <= w;
            q_two[1][0+:8] <= a[7:0];
            q_two[0][0+:8] <= a[23:16];

            q_3d <= {w, a, ~w};
            q_3d[2][1][3:0] <= a[3:0];
            q_3d[1][0+:2] <= a[15:0];
            q_3d[0][3-:2] <= a[31:16];

            q_off <= w[3:0];
            q_off[3+:2] <= a[1:0];

            q_off_outer <= w;
            q_off_outer[4:3] <= a[15:0];

            q_asc <= w[7:0];
            q_asc[2+:3] <= a[2:0];

            q_asc_dn <= w[7:0];
            q_asc_dn[5-:3] <= a[2:0];

            q_asc2 <= w;
            q_asc2[1][0+:8] <= a[7:0];
            q_asc2[0][15-:4] <= a[11:8];

            q_dyn <= w;
            q_dyn[1][idx] <= a[0];
            q_dyn[0][idx] <= a[1];
        end
    end

    always_ff @(posedge clk) begin
        q_free <= w;
        q_free[0][8+:4] <= a[3:0];
        q_free[1][15-:4] <= a[7:4];
    end

    assign o_up_hi = q_up;
    assign o_down_hi = q_down;
    assign o_two = q_two;
    assign o_3d = q_3d;
    assign o_off = q_off;
    assign o_off_outer = q_off_outer;
    assign o_asc = q_asc;
    assign o_asc_dn = q_asc_dn;
    assign o_asc2 = q_asc2;
    assign o_dyn = q_dyn;
    assign o_free = q_free;
endmodule
