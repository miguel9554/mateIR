typedef logic [2:0] unit_width_t;

interface unit_typedef_if #(parameter unit_width_t W = 3'd4);
    logic [W-1:0] data;
endinterface

module iface_unit_typedef_param (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    unit_typedef_if bus();
    assign bus.data = d[3:0];
    assign value = {4'b0, bus.data};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
