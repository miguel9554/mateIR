interface type_default_if #(parameter type T = logic [2:0]);
    T data;
    modport reader(input data);
endinterface

module type_default_leaf(type_default_if.reader bus, output logic [7:0] value);
    assign value = {5'b0, bus.data};
endmodule

module iface_type_param_default (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    type_default_if bus();
    assign bus.data = d[2:0];
    type_default_leaf u_leaf(.bus(bus), .value(value));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
