// Ascending packed vector: t[4:5] are written after the read.
module rba_asc_packed_select_fail (input logic [3:0] a, b, output logic [7:0] y, output logic [3:0] z);
    logic [0:7] t;
    always_comb begin
        t[0:3] = a;
        z = t[2:5];
        t[4:7] = b;
    end
    assign y = t;
endmodule
