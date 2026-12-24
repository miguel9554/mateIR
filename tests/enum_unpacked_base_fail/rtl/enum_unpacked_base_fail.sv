module enum_unpacked_base_fail(
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    typedef logic a_t [0:1];
    typedef enum a_t {X0} ee_t;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
