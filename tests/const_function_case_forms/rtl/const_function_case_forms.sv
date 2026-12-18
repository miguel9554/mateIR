package const_function_case_forms_pkg;
    function automatic int classify(input logic [3:0] x);
        int score = 0;
        // The Verilator constant evaluator cannot evaluate these wildcard and range items.
`ifdef VERILATOR
        if (x[3:2] == 2'b10) score += 1;
        score += (x >= 4'd6 && x <= 4'd10) ? 2 : 4;
        score += (x[3] && !x[0]) ? 8 : 16;
`else
        unique0 casez (x)
            4'b10??: score += 1;
        endcase
        priority case (x) inside
            [4'd6:4'd10]: score += 2;
            default: score += 4;
        endcase
        casex (x)
            4'b1??0: score += 8;
            default: score += 16;
        endcase
`endif
        return score;
    endfunction
    localparam int K = classify(4'd10);
endpackage

module const_function_case_forms (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_case_forms_pkg::*;
    if (K != 11) $fatal(1, "expected 11, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
