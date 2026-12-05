module compound_assign_in_ff_fail (
    input  logic       clk,
    input  logic [7:0] a,
    output logic [7:0] o
);
    logic [7:0] cnt;
    always_ff @(posedge clk) begin
        cnt += a;
        o <= cnt;
    end
endmodule
