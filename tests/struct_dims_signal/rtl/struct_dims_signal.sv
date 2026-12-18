module struct_dims_signal_lane #(parameter int W = 4) (
    input logic clk, rst_n,
    input logic [W-1:0] d,
    output logic [W-1:0] q
);
    localparam int N = 2;
    localparam type T = struct packed {
        struct packed { logic [W-1:0] data; } inner;
    };
    T payload;
    struct packed { logic [W-1:0] f; } [N-1:0] a_q, a_n;
    if ($bits(T) != W) $fatal(1, "wrong localparam type width");

    assign payload.inner.data = d;
    assign a_n[0].f = payload.inner.data;
    assign a_n[1].f = ~payload.inner.data;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            a_q <= '0;
            q <= '0;
        end else begin
            a_q <= a_n;
            q <= ($bits(a_q) == N * W) ? a_q[d[0]].f : '0;
        end
endmodule

module struct_dims_signal (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    struct_dims_signal_lane #(.W(3)) low (.clk(clk), .rst_n(rst_n), .d(d[2:0]), .q(q[2:0]));
    struct_dims_signal_lane #(.W(5)) high (.clk(clk), .rst_n(rst_n), .d(d[7:3]), .q(q[7:3]));
    logic [7:0] selected;
    always_comb begin
        struct packed { logic [7:0] data; } [1:0] value;
        value[0].data = d;
        value[1].data = ~d;
        selected = value[d[0]].data;
    end
    always_ff @(posedge clk) q_plain <= selected;
endmodule
