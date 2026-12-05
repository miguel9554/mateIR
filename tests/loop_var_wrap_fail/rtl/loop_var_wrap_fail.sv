// A 4-bit loop variable wraps from 15 to 0 (IEEE 1800-2023 12.7.1, 11.4.2), so j < 16 holds
// forever: the unrolled loop never terminates.
module loop_var_wrap_fail (
    input  wire       clk,
    input  wire [15:0] a,
    output logic [3:0] y
);
    logic [3:0] acc;
    always_comb begin
        acc = 4'd0;
        for (logic [3:0] j = 4'd0; j < 16; j++) acc = acc ^ a[j];
    end
    always_ff @(posedge clk) y <= acc;
endmodule
