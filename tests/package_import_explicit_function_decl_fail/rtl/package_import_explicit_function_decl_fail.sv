package helper;
    function automatic int f();
        return 1;
    endfunction
endpackage

package p;
    import helper::f;
    function automatic int f();
        return 2;
    endfunction
endpackage

module package_import_explicit_function_decl_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= d;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
