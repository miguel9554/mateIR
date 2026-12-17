module enum_base_offset_range_typedef_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    typedef logic [4:1] base_t;
    typedef enum base_t {A, B, C} e_t;
    e_t e;
    assign e = e_t'(d[3:0]);
    logic [7:0] result;
    assign result = {4'b0, e};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
