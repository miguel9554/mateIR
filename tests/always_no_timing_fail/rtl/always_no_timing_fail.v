// An always block without timing control must be a normal error (it used to crash).
module always_no_timing_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    always begin
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= in_data;
    end
endmodule
