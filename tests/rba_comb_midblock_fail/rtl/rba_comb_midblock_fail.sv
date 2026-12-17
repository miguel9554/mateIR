// An always_comb target read mid-block before t[7:4] is written later in the same block.
module rba_comb_midblock_fail (input logic [3:0] a, b, output logic [7:0] y);
    logic [7:0] t, u;
    always_comb begin
        t[3:0] = a;
        u = t;               // reads t[7:4] before it is assigned
        t[7:4] = b;
    end
    assign y = u ^ t;
endmodule
