module oversized_unpacked_typedef_fail(
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    typedef logic [31:0] oversized_t [0:67108863];

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
