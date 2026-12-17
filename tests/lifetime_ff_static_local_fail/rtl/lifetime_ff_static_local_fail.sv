// A static block variable in always_ff would be storage.
module lifetime_ff_static_local_fail (input logic clk, input logic [7:0] a, output logic [7:0] q);
    always_ff @(posedge clk) begin
        static logic [7:0] n;
        q <= a;
    end
endmodule
