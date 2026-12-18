package const_function_repeat_do_pkg;
    function automatic int count_down(input int start);
        int n = start;
        repeat (3) n--;
        do n -= 2; while (n > 0);
        return n;
    endfunction
    localparam int K = count_down(8);
endpackage

module const_function_repeat_do (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_repeat_do_pkg::*;
    if (K != -1) $fatal(1, "expected -1, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
