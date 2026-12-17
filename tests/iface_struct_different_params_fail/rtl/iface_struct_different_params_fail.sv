interface diff_struct_if #(parameter int W = 8);
    typedef struct packed { logic valid; logic [W-1:0] data; } payload_t;
    payload_t payload;
endinterface

module iface_struct_different_params_fail(input logic [8:0] d);
    diff_struct_if a();
    diff_struct_if #(5) b();
    assign a.payload = d;
    assign b.payload = a.payload;
endmodule
