module comb_loop_alias_instance_fail_wire(input logic [7:0] i, output logic [7:0] o);
    assign o = i;
endmodule

module comb_loop_alias_instance_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] a, b;
    comb_loop_alias_instance_fail_wire u0(.i(a), .o(b));
    comb_loop_alias_instance_fail_wire u1(.i(b), .o(a));
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= a ^ d;
    always_ff @(posedge clk) q_plain <= b;
endmodule
