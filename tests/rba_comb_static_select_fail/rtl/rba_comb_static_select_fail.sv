// A static select over bits the block writes later.
module rba_comb_static_select_fail (input logic [3:0] a, b, output logic [7:0] y, output logic [3:0] z);
    logic [7:0] t;
    always_comb begin
        t[3:0] = a;
        z = t[5:2];          // t[5:4] are written below
        t[7:4] = b;
    end
    assign y = t;
endmodule
