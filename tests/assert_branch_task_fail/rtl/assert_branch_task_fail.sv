// An assertion branch may only call message / stop tasks: a user task call is an error.
module assert_branch_task_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    task automatic report(input logic [7:0] a);
        $display("%0d", a);
    endtask

    always_comb begin
        assert (d == d) else report(d);
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= d;
    end
endmodule
