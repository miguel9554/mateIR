// An output actual of a call inside $bits is not written, but it must still be a writable
// target: a module input port is not.
module bits_unevaluated_output_input_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    function automatic logic [7:0] fout(input logic [7:0] a, output logic [7:0] o);
        o = a;
        return a;
    endfunction

    logic [7:0] w;
    always_comb w = 8'($bits(fout(d, d)));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= w;
    end
endmodule
