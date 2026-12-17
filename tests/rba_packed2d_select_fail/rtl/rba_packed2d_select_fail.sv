// The final select t[1][3:0] reads bits no write covers: the message names the original target's bits.
module rba_packed2d_select_fail (input logic [3:0] a, output logic [15:0] y, output logic [3:0] z);
    logic [1:0][7:0] t;
    always_comb begin
        t[1][7:4] = a;
        z = t[1][3:0];
        t[1][3:0] = a;
        t[0] = '0;
    end
    assign y = t;
endmodule
