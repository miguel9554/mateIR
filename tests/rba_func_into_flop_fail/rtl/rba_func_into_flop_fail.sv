// A half-written local returned into a flop's next state.
module rba_func_into_flop_fail (input logic clk, input logic [3:0] a, output logic [7:0] q);
    function automatic logic [7:0] f(input logic [3:0] v);
        logic [7:0] t;
        t[3:0] = v;
        return t;
    endfunction
    always_ff @(posedge clk) q <= f(a);
endmodule
