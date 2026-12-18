module function_continue_fail (
    input wire clk,
    input wire rst_n,
    output logic y
);
    function automatic logic f();
        for (int i = 0; i < 2; i++) begin
            continue;
        end
        return 1'b0;
    endfunction
    always_ff @(posedge clk) y <= f();
endmodule
