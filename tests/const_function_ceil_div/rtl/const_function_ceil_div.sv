package const_function_ceil_div_pkg;
    function automatic int ceil_div(input int n, input int d);
        for (ceil_div = 0; ceil_div * d < n; ceil_div++);
    endfunction
    localparam int K = ceil_div(13, 3);
endpackage

module const_function_ceil_div (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_ceil_div_pkg::*;
    if (K != 5) $fatal(1, "expected 5, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
