interface function_if #(parameter int Base = 2);
    function automatic int f();
        return Base + 1;
    endfunction
    localparam int K = f();
    logic [K-1:0] data;
    modport reader(input data);
endinterface

module const_function_interface_reader(function_if.reader p, output logic [7:0] value_o);
    if (p.K != 3) $fatal(1, "interface localparam");
    assign value_o = 8'(p.K) + 8'(p.data);
endmodule

module const_function_interface (
    input logic clk,
    input logic rst_n,
    output logic [7:0] async_o,
    output logic [7:0] plain_o
);
    function_if instance_if();
    assign instance_if.data = '0;
    logic [7:0] value;
    const_function_interface_reader reader(.p(instance_if), .value_o(value));
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) async_o <= 0;
        else async_o <= value;
    always_ff @(posedge clk) plain_o <= value;
endmodule
