module union_anonymous_member (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    typedef struct packed {
        union packed {
            logic [7:0] raw;
            struct packed { logic [3:0] hi, lo; } halves;
        } view;
    } payload_t;
    payload_t payload;
    assign payload.view.raw = d;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {payload.view.halves.lo, payload.view.halves.hi};
    always_ff @(posedge clk) q_plain <= payload.view.raw;
endmodule
