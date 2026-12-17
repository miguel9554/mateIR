interface ii #(parameter type T = logic);
endinterface

module iface_type_param_override_fail;
    ii #(.T(logic [7:0])) s();
endmodule
