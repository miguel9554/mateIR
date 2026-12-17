// A package-scoped void function call writes its output actual before the read.
module rba_pkg_task_call_order_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1
);
    logic [7:0] u, w;
    always_comb begin
        rba_pkg_task_order_pkg::t(a, u);
        w = u + b;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
        end else begin
            q_1 <= w;
        end
endmodule
