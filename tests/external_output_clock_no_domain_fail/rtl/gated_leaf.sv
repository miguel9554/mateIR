module gated_leaf (
    input  logic       clk,
    input  logic       rst_n,
    output logic [7:0] cnt
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) cnt <= '0;
        else        cnt <= cnt + 8'd1;
    end
endmodule
