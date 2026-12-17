// Ascending 2-D packed vector: t[1] is written after the nested select reads it.
module rba_asc_packed2d_select_fail (input logic [3:0] a, b, output logic [7:0] y, output logic [1:0] z);
    logic [0:1][0:3] t;
    always_comb begin
        t[0] = a;
        z = t[1][1:2];
        t[1] = b;
    end
    assign y = t;
endmodule
