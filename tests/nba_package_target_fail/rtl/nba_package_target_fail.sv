package nba_package_target_fail_pkg;
    localparam [7:0] Value = 8'h0;
endpackage

module nba_package_target_fail_child #(
    parameter int N = 0
) (
    input  wire       clk,
    input  wire [7:0] a_i,
    output reg  [7:0] y_o
);
    always @(posedge clk) begin
        y_o <= a_i;
        if (N != 0) nba_package_target_fail_pkg::Value <= a_i;
    end
endmodule

module nba_package_target_fail (
    input  wire       clk,
    input  wire [7:0] a_i,
    output wire [7:0] y_o
);
    nba_package_target_fail_child u_child (.clk(clk), .a_i(a_i), .y_o(y_o));
endmodule
