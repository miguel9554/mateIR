module rr_arb_tree (
    input  logic        clk_i,
    input  logic        rst_ni,
    input  logic        flush_i,
    input  logic [3:0]  req_i,
    input  logic [63:0] data_i,
    input  logic        gnt_i,
    output logic [3:0]  gnt_o,
    output logic        req_o,
    output logic [15:0] data_o,
    output logic [1:0]  idx_o
);
    rr_arb_tree_dut #(.NumIn(4), .DataType(logic [15:0])) dut (
        .clk_i, .rst_ni, .flush_i, .rr_i(2'b0), .req_i, .data_i, .gnt_i,
        .gnt_o, .req_o, .data_o, .idx_o
    );
endmodule
