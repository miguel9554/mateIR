// An assertion branch may only call message / stop tasks: an assignment is an error.
module assert_branch_assign_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    logic [7:0] x;
    assert property (@(posedge clk) 1'b1) else x = 8'd1;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= d ^ x;
    end
endmodule
