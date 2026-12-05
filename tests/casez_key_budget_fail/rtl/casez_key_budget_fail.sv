// First-match subtraction past the per-MUX key budget: six casez items each care one zero byte of
// a 48-bit selector, then an all-wildcard item. Its remainder (no byte zero) needs 8^6 keys, so
// the case is a located resource-limit error before the keys are built.

module casez_key_budget_fail (
    input  wire         clk,
    input  wire  [47:0] sel,
    output logic [7:0]  y_q
);
    logic [7:0] y;

    always_comb begin
        casez (sel)
            48'h????_????_??00: y = 8'd1;
            48'h????_????_00??: y = 8'd2;
            48'h????_??00_????: y = 8'd3;
            48'h????_00??_????: y = 8'd4;
            48'h??00_????_????: y = 8'd5;
            48'h00??_????_????: y = 8'd6;
            48'b?:              y = 8'd7;
        endcase
    end

    always_ff @(posedge clk) y_q <= y;
endmodule
