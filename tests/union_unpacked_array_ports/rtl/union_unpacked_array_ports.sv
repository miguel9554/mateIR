package union_array_ports_pkg;
    typedef union packed { logic [7:0] raw; logic [1:0][3:0] halves; } byte_view_t;
    typedef union packed { logic [7:0] raw; logic [3:0][1:0] pairs; } pair_view_t;
endpackage

module union_array_port_child(
    input logic [7:0] a [2],
    input union_array_ports_pkg::pair_view_t b [2],
    output logic [7:0] x [2],
    output union_array_ports_pkg::pair_view_t y [2]
);
    assign x[0] = a[1] ^ 8'h3c;
    assign x[1] = a[0] ^ 8'ha5;
    assign y[0].raw = b[0].raw + 8'd1;
    assign y[1].raw = b[1].raw - 8'd1;
endmodule

module union_unpacked_array_ports(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    import union_array_ports_pkg::*;
    byte_view_t a [2], x [2], y [2];
    assign a[0].raw = d;
    assign a[1].raw = {d[3:0], ~d[7:4]};
    union_array_port_child child(.a(a), .b(a), .x(x), .y(y));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {x[0].raw, x[1].raw};
    always_ff @(posedge clk) q_plain <= {y[0].raw, y[1].raw};
endmodule
