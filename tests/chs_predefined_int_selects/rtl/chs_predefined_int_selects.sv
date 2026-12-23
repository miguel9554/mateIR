module chs_int_select_child #(
    parameter type T = int,
    parameter int P = 0
) (
    input T data_i,
    output logic [7:0] data_o
);
    assign data_o = data_i[23:16] ^ P[23:16];
endmodule

module chs_predefined_int_selects (
    input logic clk, rst_n,
    input logic [7:0] a,
    input logic [2:0] index,
    output logic [31:0] y, z
);
    typedef logic signed [31:0] word_t;
    typedef struct packed { int data; } payload_t;
    localparam word_t P = 32'h003c0000;
    payload_t payload;
    int iv;
    integer mirror;
    byte bv;
    logic [4:0] int_index, part_index;
    logic [2:0] byte_index;
    logic signed [31:0] data_i;
    logic [7:0] child_data, child_int;
    logic [31:0] result;

    assign int_index = {2'b00, index};
    assign part_index = {1'b0, 1'b1, index};
    assign byte_index = {1'b0, index[1:0]};
    always_comb begin
        iv = {4{a}};
        iv[31] = a[0];
        iv[23:16] = a ^ 8'h96;
        iv[int_index] = a[1];
        iv[part_index +: 2] = a[3:2];
        bv = byte'(a);
        bv[7] = a[1];
        bv[6:5] = a[6:5] ^ 2'b10;
        bv[byte_index] = a[4];
        bv[byte_index +: 2] = a[2:1];
    end
    assign mirror = iv;
    assign payload.data = mirror;
    assign data_i = payload.data;
    chs_int_select_child #(.T(word_t), .P(P)) child(.data_i(payload.data), .data_o(child_data));
    chs_int_select_child #(.P(P)) default_child(.data_i, .data_o(child_int));
    assign result = {2'b00, child_data, iv[31], iv[23:16], iv[int_index], iv[part_index +: 2],
                     bv[7], bv[6:5], bv[byte_index], bv[byte_index +: 2], bv[3:0]};

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) z <= {child_int, result[23:0]};
endmodule
