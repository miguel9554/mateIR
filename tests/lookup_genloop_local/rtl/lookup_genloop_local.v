// Declared-type lookup of generate-loop-local typed signals: a packed struct
// and a packed 2D wire declared inside the loop body, read with field and
// element selects.
module lookup_genloop_local (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    typedef struct packed {
        logic [3:0] hi;
        logic [3:0] lo;
    } pair_t;

    wire [15:0] lane_sum;

    for (genvar i = 0; i < 2; i = i + 1) begin : g_lane
        pair_t p;
        wire [1:0][3:0] arr;
        assign p = (i == 0) ? a_i : b_i;
        assign arr = {p.lo ^ a_i[3:0], p.hi + b_i[3:0]};
        assign lane_sum[i*8 +: 8] = {arr[1], arr[0]} ^ {p.hi, p.lo};
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= lane_sum;
    end

    always @(posedge clk) begin
        y_o <= {lane_sum[7:0], lane_sum[15:8]};
    end
endmodule
