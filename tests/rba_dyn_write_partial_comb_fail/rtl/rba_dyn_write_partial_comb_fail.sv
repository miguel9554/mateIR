// A dynamic LHS select is a read-modify-write of the whole target: t[7:4] is unwritten.
module rba_dyn_write_partial_comb_fail (input logic [3:0] a, input logic b,
                                  input logic [2:0] idx, output logic [7:0] y);
    logic [7:0] t;
    always_comb begin
        t[3:0] = a;
        t[idx] = b;
    end
    assign y = t;
endmodule
