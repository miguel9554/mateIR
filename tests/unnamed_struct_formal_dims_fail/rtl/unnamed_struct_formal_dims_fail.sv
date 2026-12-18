package unnamed_formal_pkg;
    function automatic logic [7:0] pick(
        input struct packed { logic [7:0] value; } [3:0] entries
    );
        return entries[2].value;
    endfunction
endpackage

module unnamed_struct_formal_dims_fail(
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
