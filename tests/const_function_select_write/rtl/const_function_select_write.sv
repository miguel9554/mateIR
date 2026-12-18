package const_function_select_write_pkg;
    function automatic int f(input int n);
        bit [3:0] bits;
        bits[n] = 1'b1;
        f = 0;
        f[3:0] = bits;
    endfunction
    localparam int K = f(1);

    function automatic int runtime_f(input logic [3:0] bits, input int n);
        bits[n] = 1'b1;
        return 32'(bits);
    endfunction
endpackage

module const_function_select_write (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_select_write_pkg::*;
    if (K != 2) $fatal(1, "expected 2 for K, got %h", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= runtime_f(x[7:4], 32'(x[1:0]));
endmodule
