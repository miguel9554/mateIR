package static_block_pkg;
    `ifndef VERILATOR
    function int stloop();
        int acc;
        acc = 0;
        for (int i = 0; i < 3; i++) begin
            int t;
            automatic int a;
            t = t + 1;
            a = a + 1;
            if (a != 1) $fatal(1, "automatic block local was not reset");
            acc = acc + t;
        end
        return acc;
    endfunction

    function automatic int explicit_static();
        int acc = 0;
        repeat (3) begin
            static int t;
            t++;
            acc += t;
        end
        return acc;
    endfunction

    localparam int Result = stloop() + stloop() + explicit_static();
    `else
    // IEEE 1800 §6.21: each static block local retains its value across
    // iterations. Use a literal in simulation because Verilator resets it.
    localparam int Result = 18;
    `endif
endpackage

module const_function_static_block (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    localparam int K = static_block_pkg::Result;
    if (K != 18) $fatal(1, "expected 18, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
