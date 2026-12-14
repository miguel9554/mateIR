module type_param_child #(localparam type A = logic, T = A) (
    input T d, output T q
);
    assign q = d;
endmodule

module type_param_local_override_fail (input logic d, output logic q);
    type_param_child #(.T(bit)) u_child (.d, .q);
endmodule
