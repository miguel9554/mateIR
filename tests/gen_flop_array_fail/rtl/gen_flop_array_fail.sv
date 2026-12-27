module gen_flop_array_fail (
    input  wire       clk,
    input  wire       sel_i,
    input  wire [7:0] a_i,
    output wire [7:0] y_o
);
    if (1) begin : g
        reg [7:0] r [2];
        always @(posedge clk) begin
            case (sel_i)
                1'b0:    r[0] <= a_i;
                default: r[1] <= a_i;
            endcase
        end
        assign y_o = r[0] ^ r[1];
    end
endmodule
