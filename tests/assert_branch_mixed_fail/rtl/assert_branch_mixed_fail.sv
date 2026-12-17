// A begin/end branch with an allowed task and a disallowed assignment is an error.
module assert_branch_mixed_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    logic [7:0] x;
    lbl: assert property (@(posedge clk) 1'b1) else begin
        $error("bad");
        x = 8'd1;
        $stop();
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= d ^ x;
    end
endmodule
