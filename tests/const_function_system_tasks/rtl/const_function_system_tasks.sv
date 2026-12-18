package const_function_system_tasks_pkg;
    function automatic int f(input int n);
        if (0) $fatal(1, "unreachable");
        $display("ignored %0d", n);
        $info("constant value = %0d", n);
        return n + 1;
    endfunction
    localparam int K = f(4);
endpackage

module const_function_system_tasks (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_system_tasks_pkg::*;
    if (K != 5) $fatal(1, "expected 5, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
