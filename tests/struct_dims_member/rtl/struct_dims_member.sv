module struct_dims_member (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    typedef struct packed {
        struct packed { logic [7:0] data; } [1:0] value;
    } payload_t;
    if ($bits(payload_t) != 16) $fatal(1, "expected two packed bytes");

    payload_t payload;
    assign payload.value[0].data = d;
    assign payload.value[1].data = ~d;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= payload.value[d[0]].data;
    always_ff @(posedge clk) q_plain <= payload.value[0].data;
endmodule
