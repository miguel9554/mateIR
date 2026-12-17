// A local written in only one arm is read after the if.
module lifetime_ff_local_one_arm_fail (input logic clk, input logic c, input logic [7:0] a, output logic [7:0] q);
    always_ff @(posedge clk) begin
        automatic logic [7:0] t;
        if (c) t = a;
        q <= t;
    end
endmodule
