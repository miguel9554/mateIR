module inferred_single_bit_parameter(
    input logic clk, rst_n,
    output logic [5:0] q, q_plain
);
    function automatic logic f();
        return 1'b1;
    endfunction
    localparam LITERAL = 1'b1;
    localparam ARITH = 1'b0 + 1'b1;
    localparam REPL = {1{1'b1}};
    localparam CAST = 1'(3);
    localparam CALL = f();
    localparam COMP = 2'd1 == 2'd1;
    wire [5:0] result = {LITERAL[0], ARITH[0], REPL[0], CAST[0], CALL[0], COMP[0]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
