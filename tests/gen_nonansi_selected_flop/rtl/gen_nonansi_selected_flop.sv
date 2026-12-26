module gen_nonansi_selected_flop (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    nonansi_selected_flop u_dut (
        .clk(clk),
        .rst_n(rst_n),
        .d(d),
        .q(q),
        .q_plain(q_plain)
    );
endmodule

module nonansi_selected_flop(clk, rst_n, d, q, q_plain);
    input clk, rst_n, d;
    output q;
    reg q;
    output reg q_plain;
    if (1) begin : g
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) q <= 1'b0;
            else q <= d;
        end
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
