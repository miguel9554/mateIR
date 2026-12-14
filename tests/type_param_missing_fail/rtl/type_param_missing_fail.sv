module type_param_required #(parameter type T) (
    input T d, output T q
);
    assign q = d;
endmodule

module type_param_missing_fail (input logic d, output logic q);
    type_param_required u_child (.d, .q);
endmodule
