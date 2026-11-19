module ws_dynbit_after_slice_comb (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    input  wire [1:0] k,
    input  wire       s,
    input  wire       b,
    output reg  [3:0] q_slice,
    output reg  [3:0] q_whole,
    output reg  [3:0] q_uncond
);
    logic [3:0] y_slice, y_whole, y_uncond;

    // slice writes, then a dynamic-bit write in a branch
    always_comb begin
        y_slice[1:0] = x[1:0];
        y_slice[3:2] = x[3:2];
        if (s) y_slice[k] = b;
    end

    // whole write + static-bit write, then a dynamic-bit write in a branch
    always_comb begin
        y_whole = x;
        y_whole[0] = ~x[1];
        if (s) y_whole[k] = b;
    end

    // slice writes, then an unconditional dynamic-bit write
    always_comb begin
        y_uncond[1:0] = x[1:0];
        y_uncond[3:2] = ~x[3:2];
        y_uncond[k] = b;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_slice <= 4'h0;
            q_whole <= 4'h0;
        end else begin
            q_slice <= y_slice;
            q_whole <= y_whole;
        end

    always_ff @(posedge clk) q_uncond <= y_uncond;
endmodule
