interface ii;
    localparam int S = 1;
endinterface

module iface_body_localparam_override_fail;
    ii #(.S(2)) s();
endmodule
