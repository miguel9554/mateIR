// Control: an always_comb target whose upper bits are never written (end-of-block coverage check).
module comb_partial_never_fail (input logic [3:0] a, output logic [7:0] y);
    logic [7:0] t;
    always_comb begin
        t[3:0] = a;
    end
    assign y = t;
endmodule
