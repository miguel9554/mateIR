// Declared-type lookup of a begin..end-block local inside a function: a typed
// packed 2D local read with element selects.
module lookup_func_block_local (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    function automatic [7:0] mix(input [7:0] x, input [7:0] k);
        begin : blk
            logic [3:0][1:0] t;
            t = x ^ k;
            mix = {t[0], t[3], t[1], t[2]};
        end
    endfunction

    wire [7:0] m0 = mix(a_i, b_i);
    wire [7:0] m1 = mix(b_i, 8'h5a);

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {m0, m1};
    end

    always @(posedge clk) begin
        y_o <= {m1, m0};
    end
endmodule
