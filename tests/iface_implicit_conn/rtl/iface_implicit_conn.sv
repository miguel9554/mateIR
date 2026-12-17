interface implicit_if;
    logic [7:0] data;
    modport reader(input data);
endinterface

module implicit_leaf(input logic clk, implicit_if.reader s, output logic [7:0] value);
    always_ff @(posedge clk) value <= s.data;
endmodule

module iface_implicit_conn (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    implicit_if s();
    assign s.data = d;
    implicit_leaf u_leaf(.clk, .s, .value(value));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
