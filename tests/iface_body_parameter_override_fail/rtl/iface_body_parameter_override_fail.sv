interface ii;
    parameter int S = 1;
endinterface

module iface_body_parameter_override_fail;
    ii #(.S(2)) s();
endmodule
