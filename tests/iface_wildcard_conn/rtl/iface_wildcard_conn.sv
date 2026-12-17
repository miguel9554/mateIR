interface wildcard_if #(parameter int W = 3);
    logic [W-1:0] data;
    modport reader(input data);
endinterface

module wildcard_leaf(wildcard_if.reader s, wildcard_if.reader t, output logic [7:0] value);
    assign value = 8'(s.data) ^ (8'(t.data) << 4);
endmodule

module wildcard_middle(wildcard_if.reader s, wildcard_if.reader alternate,
                       output logic [7:0] value);
    wildcard_leaf u_leaf(.*, .t(alternate));
endmodule

module iface_wildcard_conn (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    wildcard_if #(4) s();
    wildcard_if t();
    wildcard_if alternate();
    assign s.data = d[3:0];
    assign t.data = 3'b111;
    assign alternate.data = d[6:4];
    wildcard_middle u_middle(.*);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
