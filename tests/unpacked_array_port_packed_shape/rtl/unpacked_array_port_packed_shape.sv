module unpacked_port_leaf (
    input logic [7:0] i [2],
    output logic [1:0][3:0] o [2]
);
    assign o[0] = i[1];
    assign o[1] = i[0];
endmodule

module unpacked_array_port_packed_shape (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [1:0][3:0] a [2];
    logic [8:1] b [2];
    assign a[0] = d;
    assign a[1] = {d[3:0], d[7:4]};
    unpacked_port_leaf u(.i(a), .o(b));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= b[0];
    end
    always_ff @(posedge clk) raw <= b[1];
endmodule
