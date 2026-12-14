module value_param_child #(parameter int N = 1) (
    input logic [N-1:0] d, output logic [N-1:0] q
);
    assign q = d;
endmodule

module value_param_type_override_fail (input logic d, output logic q);
    value_param_child #(.N(logic)) u_child (.d, .q);
endmodule
