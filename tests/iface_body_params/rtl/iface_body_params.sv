interface body_params_if #(parameter int W = 16);
    localparam int S = W / 8;
    typedef logic [S-1:0] strb_t;
    strb_t strb;
    modport reader(input strb);
endinterface

module body_params_leaf(body_params_if.reader bus, output logic [7:0] value);
    assign value = 8'(bus.strb) ^ 8'(bus.S);
endmodule

module body_params_middle(body_params_if.reader bus, output logic [7:0] value);
    body_params_leaf u_leaf(.bus(bus), .value(value));
endmodule

module iface_body_params (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    body_params_if a();
    body_params_if #(.W(32)) b();
    logic [7:0] va, vb;
    assign a.strb = d[1:0];
    assign b.strb = d[7:4];
    body_params_middle u_a(.bus(a), .value(va));
    body_params_middle u_b(.bus(b), .value(vb));
    assign value = va ^ vb;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
