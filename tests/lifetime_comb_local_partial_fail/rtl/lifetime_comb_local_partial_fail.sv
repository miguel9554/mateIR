// A block-local read before it is fully assigned.
module lifetime_comb_local_partial_fail (input logic [7:0] a, output logic [7:0] y);
    always_comb begin
        logic [7:0] tmp;
        tmp[3:0] = a[3:0];
        y = tmp;
        tmp[7:4] = a[7:4];
    end
endmodule
