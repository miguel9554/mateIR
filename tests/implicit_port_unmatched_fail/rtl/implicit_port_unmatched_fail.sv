// `.*` binds ports to same-named signals only. Input `b` of the child has no
// same-named signal in this scope, so the instance must be rejected.
module implicit_port_unmatched_child (
    input  logic       clk,
    input  logic [3:0] a,
    input  logic [3:0] b,
    output logic [3:0] y
);
    always_ff @(posedge clk) y <= a ^ b;
endmodule

module implicit_port_unmatched_fail (
    input  logic       clk,
    input  logic [3:0] a,
    input  logic [3:0] other,
    output logic [3:0] y
);
    implicit_port_unmatched_child u_child (.*);
endmodule
