module ws_dynbit_after_slice_seq (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    input  wire [2:0] k,
    input  wire       s,
    input  wire       b,
    output reg  [7:0] q_slice,
    output reg  [7:0] q_branch
);
    // slice write, then an unconditional dynamic-bit write; async reset
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_slice <= 8'h5a;
        else begin
            q_slice[7:4] <= a;
            q_slice[3:0] <= ~a;
            q_slice[k] <= b;
        end

    // slice write, then a dynamic-bit write in a branch; no reset
    always_ff @(posedge clk) begin
        q_branch[7:4] <= a;
        q_branch[3:0] <= a ^ 4'h6;
        if (s) q_branch[k] <= b;
    end
endmodule
