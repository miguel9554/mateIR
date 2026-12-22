package package_range_consts;
    typedef struct packed { logic [3:0] data; } word_t;
    localparam word_t [1:0] ARR = {4'h9, 4'h7};
endpackage

module package_struct_array_range_fail(input logic clk, output logic [7:0] q);
    always_ff @(posedge clk) q <= {package_range_consts::ARR[1:0]};
endmodule
