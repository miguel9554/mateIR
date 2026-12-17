module localparam_type_override_child(input logic d, output logic q);
    localparam type T = logic;
    T value;
    assign value = d;
    assign q = value;
endmodule

module localparam_type_override_fail(input logic d, output logic q);
    localparam_type_override_child #(.T(bit)) u_child (.d, .q);
endmodule
