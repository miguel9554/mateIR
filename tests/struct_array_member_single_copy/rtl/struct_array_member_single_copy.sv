module struct_array_member_single_copy(
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    typedef struct { logic m [1]; } payload_t;
    payload_t s;
    logic a [1];
    assign a[0] = d;
    assign s.m = a;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= s.m[0];
    always_ff @(posedge clk) q_plain <= s.m[0];
endmodule
