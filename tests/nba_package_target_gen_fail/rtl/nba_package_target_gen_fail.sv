package nba_package_target_gen_fail_pkg;
    localparam [7:0] Value = 8'h0;
endpackage

module nba_package_target_gen_fail (
    input  wire       clk,
    input  wire [7:0] a_i,
    output wire [7:0] y_o
);
    localparam int N = 0;

    if (N == 0) begin : g
        reg [7:0] r;
        always @(posedge clk) begin
            r <= a_i;
            if (N != 0) nba_package_target_gen_fail_pkg::Value <= a_i;
        end
        assign y_o = r;
    end
endmodule
