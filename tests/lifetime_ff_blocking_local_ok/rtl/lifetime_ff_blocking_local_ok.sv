// A local variable in always_ff is a temporary: blocking writes to it, nonblocking writes to the flops.
module lifetime_ff_blocking_local_ok (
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
            automatic logic [7:0] t;
            t = a + b;
            t = t ^ a;
            t[0] = 1'b1;
            q_1 <= t;
            if (a[0]) begin
                automatic logic [7:0] u = a + 8'd1;
                u += b;
                q_2 <= u;
            end else begin
                q_2 <= b;
            end
        end
endmodule
