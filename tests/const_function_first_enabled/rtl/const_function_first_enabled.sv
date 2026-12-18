package const_function_first_enabled_pkg;
    function automatic int get_first_enabled_multi(input logic [7:0] mask);
        for (int i = 0; i < 8; i++)
            if (mask[i]) return i;
        return -1;
    endfunction
    localparam int K = get_first_enabled_multi(8'h50);
endpackage

module const_function_first_enabled (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_first_enabled_pkg::*;
    if (K != 4) $fatal(1, "expected 4, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= get_first_enabled_multi(x);
endmodule
