// An unpacked struct declared inside a for-generate block and registered
// field by field by an always_ff in that block (a generate-local struct flop).
module gen_local_struct_flop (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [7:0]  y_arst_o,
    output reg  [7:0]  y_o
);
    typedef struct {
        logic [3:0] hi;
        logic [3:0] lo;
    } pair_t;

    wire [15:0] lane;

    for (genvar i = 0; i < 2; i = i + 1) begin : g
        pair_t gs;
        always_ff @(posedge clk) begin
            gs.hi <= (i == 0) ? a_i[3:0] : b_i[7:4];
            gs.lo <= (i == 0) ? a_i[7:4] : b_i[3:0];
        end
        assign lane[i*8 +: 8] = {gs.lo, gs.hi};
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 8'h00;
        else        y_arst_o <= lane[7:0];
    end

    always @(posedge clk) begin
        y_o <= lane[15:8] ^ lane[7:0];
    end
endmodule
