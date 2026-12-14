module type_param_child #(parameter type T = logic) (
    input T d, output T q
);
    assign q = d;
endmodule

module type_param_duplicate_override_fail (input logic d, output logic q);
    type_param_child #(.T(), .T(logic)) u_child (.d, .q);
endmodule
