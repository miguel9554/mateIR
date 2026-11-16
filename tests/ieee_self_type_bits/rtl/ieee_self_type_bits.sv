// IEEE 1800-2023 11.6 self-determined types seen through $bits: the width of an operator
// result is its self-determined width, not the width of one operand.
module ieee_self_type_bits (
    input  logic              clk,
    input  logic              rst_n,
    input  logic              sel,
    input  logic [2:0]        a,
    input  logic [4:0]        b,
    input  logic [3:0]        u4,
    input  logic signed [3:0] s4,
    input  logic [7:0]        a8,
    output logic [7:0]        bits_mixed_sum,
    output logic [7:0]        bits_concat,
    output logic [7:0]        bits_unsized_add,
    output logic [7:0]        bits_call,
    output logic [7:0]        bits_cond,
    output logic [3:0]        pk_sel,
    output logic [7:0]        sum_out
);

    function automatic logic [7:0] f(input logic [7:0] x);
        f = x ^ 8'h5a;
    endfunction

    function automatic logic [1:0][3:0] pf(input logic [7:0] x);
        pf = x;
    endfunction

    // Flops with asynchronous reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            bits_mixed_sum   <= 8'd0;
            bits_concat      <= 8'd0;
            bits_unsized_add <= 8'd0;
            bits_call        <= 8'd0;
            bits_cond        <= 8'd0;
        end else begin
            bits_mixed_sum   <= 8'($bits(s4 + u4));
            bits_concat      <= 8'($bits({a, b}));
            bits_unsized_add <= 8'($bits(a8 + 1));
            bits_call        <= 8'($bits(f(a8)));
            bits_cond        <= 8'($bits(sel ? {a8, 4'd0} + 12'd1 : {8'd0, u4}));
        end
    end

    // Flops without reset.
    always_ff @(posedge clk) begin
        pk_sel  <= pf(a8)[1];
        sum_out <= a8 + {4'd0, u4};
    end

endmodule
