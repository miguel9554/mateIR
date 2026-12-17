// Block-local variables in always_comb / always @* behave like subroutine locals.
module lifetime_comb_block_local_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    logic [7:0] y1, y2, y3;
    always_comb begin
        logic [7:0] tmp;
        tmp = a & b;
        y1 = tmp ^ a;
    end
    always @* begin
        automatic logic [7:0] k = a + 8'd1;
        static logic [7:0] s;
        s = k ^ b;
        y2 = s + k;
    end
    always_comb begin
        y3 = a;
        begin
            logic [7:0] inner;
            inner[3:0] = b[3:0];
            inner[7:4] = inner[3:0] + 4'd1;
            y3 = y3 ^ inner;
        end
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
            q_2 <= 8'h00;
            q_3 <= 8'h00;
        end else begin
            q_1 <= y1;
            q_2 <= y2;
            q_3 <= y3;
        end
endmodule
