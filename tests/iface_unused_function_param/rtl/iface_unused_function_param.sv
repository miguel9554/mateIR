package unused_param_pkg;
    function automatic int get_width(input int base);
        return base + 1;
    endfunction
endpackage

interface unused_function_if;
    localparam int W = unused_param_pkg::get_width(3);
    logic [W-1:0] data;
endinterface

module iface_unused_function_param (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    assign value = d;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
