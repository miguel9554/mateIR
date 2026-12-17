// An automatic initializer in a loop body runs on every iteration (IEEE 1800-2023 6.21); a keyword-less
// local in a nested block of a function is automatic.
module lifetime_loop_nested_init_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [15:0] q_1,
    output logic [7:0] q_2
);
    logic [15:0] y;
    always_comb begin
        for (int i = 0; i < 4; i++) begin
            automatic logic [3:0] acc = 4'd0;
            acc += {a, b}[4*i +: 4];
            acc += 4'd1;
            y[4*i +: 4] = acc;
        end
    end
    function automatic logic [7:0] f(input logic [7:0] v);
        logic [7:0] r = 8'd0;
        if (v[0]) begin
            logic [7:0] k = 8'd7;
            r = k + v;
        end else begin
            logic [7:0] k = 8'd9;
            r = k ^ v;
        end
        return r;
    endfunction
    logic [7:0] z;
    always_comb z = f(a) + f(b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= '0;
            q_2 <= '0;
        end else begin
            q_1 <= y;
            q_2 <= z;
        end
endmodule
