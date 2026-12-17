// A function reads a signal the calling block writes later.
module rba_func_reads_block_target_fail (input logic [7:0] a, output logic [7:0] y);
    logic [7:0] u, w;
    function automatic logic [7:0] f(input logic [7:0] v);
        return v + u;
    endfunction
    always_comb begin
        w = f(a);
        u = a;
    end
    assign y = w;
endmodule
