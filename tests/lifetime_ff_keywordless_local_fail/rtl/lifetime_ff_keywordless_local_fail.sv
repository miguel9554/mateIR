// Without a keyword a block variable is static; in always_ff that would be storage.
module lifetime_ff_keywordless_local_fail (input logic clk, input logic [7:0] a, output logic [7:0] q);
    always_ff @(posedge clk) begin
        logic [7:0] n;
        q <= a;
    end
endmodule
