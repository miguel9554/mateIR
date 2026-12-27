package bits_signal_wildcard_constant_p;
    localparam int W = 2;
endpackage

module bits_signal_wildcard_constant (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [4:0] a,
    output logic [31:0] y,
    output logic [3:0] y_plain
);
    import bits_signal_wildcard_constant_p::*;
    logic [3:0] S;
    localparam int K = $bits(S);
    assign S = a[3:0];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= '0;
        else y <= K ^ {28'b0, S};
    always_ff @(posedge clk) y_plain <= S;
endmodule
