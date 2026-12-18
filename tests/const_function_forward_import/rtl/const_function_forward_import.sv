package forward_import_values;
    localparam int K = 2;
endpackage

package forward_import_pkg;
    import forward_import_values::K;
    localparam int Base = 3;
    localparam int Result = f();
    function automatic int f();
        return K + Base;
    endfunction
endpackage

module const_function_forward_import (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    localparam int K = forward_import_pkg::Result;
    if (K != 5) $fatal(1, "expected 5, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
