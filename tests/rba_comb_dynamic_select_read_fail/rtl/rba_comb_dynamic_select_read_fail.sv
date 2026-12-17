// A dynamic select reads any bit: the whole target must be written.
module rba_comb_dynamic_select_read_fail (input logic [3:0] a, b, input logic [2:0] idx, output logic [7:0] y, output logic z);
    logic [7:0] t;
    always_comb begin
        t[3:0] = a;
        z = t[idx];
        t[7:4] = b;
    end
    assign y = t;
endmodule
