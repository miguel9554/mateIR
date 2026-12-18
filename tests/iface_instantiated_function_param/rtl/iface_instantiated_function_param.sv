package unused_param_pkg;
    function automatic int get_width(input int base);
        return base + 1;
    endfunction
endpackage

interface unused_function_if;
    localparam int W = unused_param_pkg::get_width(3);
    logic [W-1:0] data;
endinterface

module iface_instantiated_function_param (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    unused_function_if s();
    localparam int K = unused_param_pkg::get_width(3);
    if (K != 4) $fatal(1, "expected W = 4");
    assign s.data = x[3:0];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= 32'(s.data);
    end
    always_ff @(posedge clk) runtime_o <= unused_param_pkg::get_width(32'(x));
endmodule
