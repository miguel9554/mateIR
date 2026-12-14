module fifo_v3 (
    input  logic        clk_i,
    input  logic        rst_ni,
    input  logic        flush_i,
    input  logic        push_i,
    input  logic        pop_i,
    input  logic [15:0] data_i,
    output logic        full_o,
    output logic        empty_o,
    output logic [2:0]  usage_o,
    output logic [15:0] data_o
);
    fifo_v3_dut #(.DEPTH(5), .dtype(logic [15:0])) dut (
        .clk_i, .rst_ni, .flush_i, .testmode_i(1'b0),
        .push_i, .pop_i, .data_i, .full_o, .empty_o, .usage_o, .data_o
    );
endmodule
