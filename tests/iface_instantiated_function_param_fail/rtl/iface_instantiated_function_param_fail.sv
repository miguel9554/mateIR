package unused_param_pkg;
    function automatic int get_width(input int base);
        return base + 1;
    endfunction
endpackage

interface unused_function_if;
    localparam int W = unused_param_pkg::get_width(3);
    logic [W-1:0] data;
endinterface

module iface_instantiated_function_param_fail;
    unused_function_if s();
endmodule
