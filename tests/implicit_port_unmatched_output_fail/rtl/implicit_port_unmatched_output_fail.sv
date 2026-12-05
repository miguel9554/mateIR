// `.*` binds ports to same-named signals only. Output `z` of the child has no
// same-named signal in this scope, so the instance must be rejected.
module implicit_port_unmatched_output_child (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y,
    output logic [3:0] z
);
    always_ff @(posedge clk) begin
        y <= a;
        z <= ~a;
    end
endmodule

module implicit_port_unmatched_output_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    implicit_port_unmatched_output_child u_child (.*);
endmodule
