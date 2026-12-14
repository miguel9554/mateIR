module cdc_2phase (
    input  logic        src_clk_i,
    input  logic        src_rst_ni,
    input  logic [15:0] src_data_i,
    input  logic        src_valid_i,
    output logic        src_ready_o,

    input  logic        dst_clk_i,
    input  logic        dst_rst_ni,
    input  logic        dst_ready_i,
    output logic [15:0] dst_data_o,
    output logic        dst_valid_o
);
    cdc_2phase_dut #(.T(logic [15:0])) dut (
        .src_clk_i, .src_rst_ni, .src_data_i, .src_valid_i, .src_ready_o,
        .dst_clk_i, .dst_rst_ni, .dst_ready_i, .dst_data_o, .dst_valid_o
    );
endmodule
