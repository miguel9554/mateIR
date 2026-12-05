module gated_leaf (
    input  logic       clk,
    input  logic       rst_n,
    output logic [7:0] cnt
);
    logic [7:0] cnt_r;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) cnt_r <= '0;
        else        cnt_r <= cnt_r + 8'd1;
    end

    // No async reset: a flop on the gated clock that is not reset.
    always_ff @(posedge clk) cnt <= cnt_r;
endmodule
