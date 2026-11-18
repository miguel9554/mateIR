// Every branch writes x[7:6] and x[1:0] of an unseeded combinational target, so x[5:2] has no
// driver in any branch: one case MUX for x cannot be built (unsupported, located error).

module case_partial_gap_fail (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [1:0] sel,
    input  wire  [7:0] w,
    output logic [7:0] x_q
);
    logic [7:0] x;

    always_comb begin
        case (sel)
            2'd0: begin x[7:6] = w[1:0]; x[1:0] = w[3:2]; end
            default: begin x[7:6] = w[5:4]; x[1:0] = w[7:6]; end
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) x_q <= 8'h00;
        else x_q <= x;
    end
endmodule
