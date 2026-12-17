// A block variable without a keyword is static in always_comb, so its initializer is storage.
module lifetime_comb_static_init_fail (input logic [7:0] a, output logic [7:0] y);
    always_comb begin
        logic [7:0] k = a;
        y = k + 8'd1;
    end
endmodule
