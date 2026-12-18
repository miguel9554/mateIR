package const_function_obi_pkg;
    typedef struct packed { int unsigned depth; int unsigned width; } cfg_t;
    function automatic cfg_t obi_default_cfg(input cfg_t base);
        obi_default_cfg = '{depth: base.depth + 1, width: base.width};
    endfunction
    localparam cfg_t C = obi_default_cfg('{depth: 2, width: 8});
    localparam int K = C.depth + C.width;
endpackage

module const_function_obi (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_obi_pkg::*;
    if (K != 11) $fatal(1, "expected 11, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
