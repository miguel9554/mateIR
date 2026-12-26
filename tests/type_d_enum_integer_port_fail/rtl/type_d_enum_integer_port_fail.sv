package port_types;
    typedef enum logic [1:0] {A, B} a_t;
endpackage
module child(input port_types::a_t e, output logic q);
    assign q = e[0];
endmodule
module type_d_enum_integer_port_fail(input logic [1:0] d, output logic q);
    child u(.e(d), .q(q));
endmodule
