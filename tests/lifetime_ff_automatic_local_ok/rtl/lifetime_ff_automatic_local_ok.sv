// An automatic block-local with an initializer in always_ff is a temporary, not storage.
module lifetime_ff_automatic_local_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
            q_2 <= 8'h00;
        end else begin
            automatic logic [7:0] n = a + b;
            q_1 <= n ^ a;
            q_2 <= n;
        end
endmodule
