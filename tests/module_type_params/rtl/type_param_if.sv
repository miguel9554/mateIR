interface type_param_if;
    logic value;
    modport consumer(input value);
endinterface

module type_param_if_child #(
    parameter type T = logic [1:0]
) (
    type_param_if.consumer in_if[0:$bits(T)-1],
    output logic result
);
    assign result = in_if[0].value ^ in_if[1].value;
endmodule
