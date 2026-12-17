// bus[0].data is written by this block after the read.
module rba_iface_array_member_fail (input logic [7:0] a, output logic [7:0] y);
    arr_if #(.W(8)) bus[2]();
    always_comb begin
        y = bus[0].data;
        bus[0].data = a;
    end
    assign bus[1].data = a;
    assign bus[0].valid = 1'b1;
    assign bus[1].valid = 1'b1;
endmodule
