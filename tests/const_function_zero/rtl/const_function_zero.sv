package const_function_zero_pkg;
    function automatic int zero_locals(input int n);
        int i;
        logic [3:0] bits;
        // The Verilator constant evaluator propagates X for this uninitialized logic.
`ifdef VERILATOR
        i = 0;
        bits = '0;
`endif
        return i + 32'(bits) + n;
    endfunction
    localparam int K = zero_locals(13);
endpackage

module const_function_zero (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_zero_pkg::*;
    if (K != 13) $fatal(1, "expected 13, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
