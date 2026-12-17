// A block-local is not visible after its block.
module lifetime_local_out_of_scope_fail (input logic [7:0] a, output logic [7:0] y);
    always_comb begin
        begin
            logic [7:0] t;
            t = a;
        end
        y = t;
    end
endmodule
