// always_ff without timing control inside a generate block.
module always_no_timing_generate_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    generate if (1) begin : g_blk
        always_ff out_data <= in_data;
    end endgenerate
endmodule
