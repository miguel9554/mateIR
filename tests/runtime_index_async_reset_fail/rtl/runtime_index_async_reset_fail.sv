module runtime_index_async_reset_fail (
    input logic clk, rst_n, i, d,
    output logic q
);
    logic v [0:1];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) v[0] <= 0;
        else v[i] <= d;
    always_ff @(posedge clk) q <= v[1];
endmodule
