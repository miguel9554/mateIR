module type_param_child #(parameter type T = logic) (
    input T d, output T q
);
    assign q = d;
endmodule

module type_param_value_override_fail (input logic d, output logic q);
    localparam int N = 1;
    type_param_child #(.T(N)) u_child (.d, .q);
endmodule
