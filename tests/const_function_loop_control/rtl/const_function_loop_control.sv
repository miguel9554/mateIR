package const_function_loop_control_pkg;
    function automatic int loop_control(input int n);
        int sum = 0;
        for (int i = 0; i < n; i += 1) begin
            if (i == 2) continue;
            if (i == 5) break;
            sum += i;
        end
        return sum;
    endfunction
    localparam int K = loop_control(9);
endpackage

module const_function_loop_control (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_loop_control_pkg::*;
    if (K != 8) $fatal(1, "expected 8, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
