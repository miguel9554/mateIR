module struct_dims_port_child (
    input struct packed { logic [7:0] data; } [1:0] value,
    output logic [7:0] selected
);
    assign selected = value[value[0].data[0]].data;
endmodule

module struct_dims_port (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] selected;
    struct_dims_port_child child (.value({~d, d}), .selected(selected));
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= selected;
    always_ff @(posedge clk) q_plain <= selected;
endmodule
