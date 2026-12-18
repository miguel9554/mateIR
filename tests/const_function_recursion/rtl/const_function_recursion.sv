package const_function_recursion_pkg;
    function automatic int sum_to(input int n);
        // The Verilator DPI simulation cannot clone a recursive package function.
`ifdef VERILATOR
        return n * (n + 1) / 2;
`else
        if (n == 0) return 0;
        return n + sum_to(n - 1);
`endif
    endfunction
    localparam int K = sum_to(6);
endpackage

module const_function_recursion (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_recursion_pkg::*;
    if (K != 21) $fatal(1, "expected 21, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
