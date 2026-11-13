// A string literal wider than 64 bits in a comparison is legal SV that the constant
// evaluator cannot fold (unsupported, so the probe falls through to the dynamic path). The DFG
// builder does not support string literals, so the error must come from there, with a location,
// not from a "does not fit in int64_t" constant-evaluator rejection.
module const_eval_string_wide_fail (
    input  logic [95:0] s,
    output logic [7:0]  y
);
    always_comb begin
        if ("hello world!" == s) y = 8'd1;
        else                     y = 8'd2;
    end
endmodule
