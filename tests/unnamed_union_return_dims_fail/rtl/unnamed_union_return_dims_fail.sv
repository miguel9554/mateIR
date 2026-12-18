module unnamed_union_return_dims_fail(
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    function automatic union packed { logic [7:0] raw; } [3:0] value();
        return '0;
    endfunction
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
