package const_function_while_pkg;
    function automatic int get_parity_width(input int width);
        int p = 0;
        while ((1 << p) < (width + p + 1)) ++p;
        return p;
    endfunction
    localparam int K = get_parity_width(64);
endpackage

module const_function_while (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_while_pkg::*;
    if (K != 7) $fatal(1, "expected 7, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
