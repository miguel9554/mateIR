interface width_local_if #(parameter int W = 6);
    localparam int S = W / 2;
    logic [S-1:0] x;
    modport reader(input x);
endinterface

module width_local_leaf(width_local_if.reader b, output logic [b.S+3:0] value);
    assign value = {b.x, 4'b1010};
endmodule

module iface_body_param_port_width (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    width_local_if #(8) bus();
    logic [7:0] value;
    assign bus.x = d[3:0];
    width_local_leaf u(.b(bus), .value(value));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
