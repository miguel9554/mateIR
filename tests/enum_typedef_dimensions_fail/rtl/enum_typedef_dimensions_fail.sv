module enum_typedef_dimensions_fail(input logic clk, rst_n, d, output logic q, q_plain);
    typedef enum logic { A, B } [1:0] e_t;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
