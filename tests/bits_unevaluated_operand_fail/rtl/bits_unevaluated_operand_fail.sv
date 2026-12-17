// $bits(v) is not a read of v, but the plain use of v before its assignment still is.
module bits_unevaluated_operand_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] bits_v,
    output logic [7:0] q
);
    logic [7:0] v;
    logic [7:0] w_bits, w_read;

    always_comb begin
        w_bits = 8'($bits(v));
        w_read = v;
        v = d;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            bits_v <= 8'd0;
            q      <= 8'd0;
        end else begin
            bits_v <= w_bits;
            q      <= w_read;
        end
    end
endmodule
