package chs_ports_pkg;
    typedef struct packed { logic [2:0] first; logic [4:0] last; } payload_t;
endpackage

module chs_aggregate_child (
    input chs_ports_pkg::payload_t data_i,
    input logic [7:0] array_i [0:1],
    output logic [15:0] result
);
    assign result = {data_i.last ^ array_i[0][4:0], array_i[1], data_i.first};
endmodule

module chs_implicit_aggregate (
    input logic clk, rst_n,
    input logic [7:0] a, b, output logic [15:0] y, z
);
    chs_ports_pkg::payload_t data_i;
    logic [7:0] array_i [0:1];
    logic [15:0] result, explicit_result;

    assign data_i = {a[2:0], b[4:0]};
    assign array_i[0] = a;
    assign array_i[1] = b;
    chs_aggregate_child implicit_child(.data_i, .array_i, .result(result));
    chs_aggregate_child explicit_child(.data_i(data_i), .array_i(array_i), .result(explicit_result));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) z <= explicit_result;
endmodule
