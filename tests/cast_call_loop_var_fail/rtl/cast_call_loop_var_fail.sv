module cast_call_loop_var_fail (
    input logic clk,
    input logic [7:0] s,
    output logic [11:0] q
);
    localparam int j = 5;
    function automatic int f(input int n);
        return n + 1;
    endfunction

    always_ff @(posedge clk) begin
        for (int j = 0; j < 3; j++) begin
            q[j*4 +: 4] <= f(f(j))'(s);
        end
    end
endmodule
