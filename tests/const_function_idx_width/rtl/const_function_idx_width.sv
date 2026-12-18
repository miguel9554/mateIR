package const_function_idx_width_pkg;
    function automatic int idx_width(input int count);
        if (count < 2) return 1;
        return $clog2(count);
    endfunction
    localparam int K = idx_width(9);
endpackage

module const_function_idx_width (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_idx_width_pkg::*;
    if (K != 4) $fatal(1, "expected 4, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
