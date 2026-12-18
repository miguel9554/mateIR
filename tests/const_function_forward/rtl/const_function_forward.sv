package const_function_forward_pkg;
    function automatic int outer(input int n);
        return add_one(n) * 2;
    endfunction
    localparam int K = outer(5);
    function automatic int add_one(input int n);
        return n + 1;
    endfunction
endpackage

module const_function_forward (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_forward_pkg::*;
    if (K != 12) $fatal(1, "expected 12, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= outer(32'(x));
endmodule
