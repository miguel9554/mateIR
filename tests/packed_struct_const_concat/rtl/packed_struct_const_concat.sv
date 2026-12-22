package packed_struct_consts;
    typedef struct packed {
        logic [1:0] tag;
        logic [1:0] data;
    } word_t;
    localparam word_t A = '{tag: 2'b10, data: 2'b01};
    localparam word_t B = '{tag: 2'b01, data: 2'b11};
    localparam word_t [1:0] ARR = {A, B};
    /* verilator lint_off ASCRANGE */
    localparam word_t [0:1] ASC = {A, B};
    /* verilator lint_on ASCRANGE */
    localparam logic [3:0] V = 4'b1010;
    localparam logic [3:0] U [0:1] = '{4'h3, 4'hc};
    typedef struct packed { logic [1:0][1:0] arr; } holder_t;
    localparam holder_t S = '{arr: 4'b1001};
    typedef union packed { logic [3:0] raw; word_t word_bits; } union_t;
    localparam union_t UN = 4'hb;
    typedef enum logic [1:0] { E = 2'b10, F = 2'b01 } enum_t;
    localparam enum_t EC = F;
endpackage

module packed_struct_const_concat (
    input logic clk, rst_n, mask,
    output logic [23:0] paired_q,
    output logic [11:0] resized_q,
    output logic [31:0] selected_q,
    output logic [20:0] members_q,
    output logic [11:0] ops_q
);
    typedef struct packed {
        logic [1:0] tag;
        logic [1:0] data;
    } other_word_t;

    packed_struct_consts::word_t [1:0] repeated_value, descending;
    /* verilator lint_off ASCRANGE */
    other_word_t [0:1] ascending;
    /* verilator lint_on ASCRANGE */
    other_word_t [0:0] single_value;
    other_word_t [1:0] wider_rhs;
    other_word_t [1:0] reordered, replicated;
    assign reordered = {packed_struct_consts::ARR[0], packed_struct_consts::ARR[1]};
    assign replicated = {2{packed_struct_consts::ARR[1]}};

    localparam packed_struct_consts::word_t X = packed_struct_consts::ARR[0];
    localparam int SELECT_WIDTH = $bits(packed_struct_consts::ARR[0]);
    localparam logic A_BIT = packed_struct_consts::A[0];
    localparam logic [1:0] A_RANGE = packed_struct_consts::A[2:1];
    localparam logic A_INDEXED = packed_struct_consts::A[0+:1];
    logic [SELECT_WIDTH-1:0] param_bits;
    assign param_bits = X;
    if (X != 4'h7 || SELECT_WIDTH != 4 ||
        packed_struct_consts::ASC[0] != 4'h9 ||
        A_BIT != 1'b1 || A_RANGE != 2'b00 || A_INDEXED != 1'b1 ||
        packed_struct_consts::V[1] != 1'b1 ||
        packed_struct_consts::U[1] != 4'hc) begin : bad_constant_select
        $fatal(1, "wrong package constant select");
    end

    assign repeated_value = {2{packed_struct_consts::A}};
    assign descending = {packed_struct_consts::A, packed_struct_consts::B};
    assign ascending = {packed_struct_consts::A, packed_struct_consts::B};
    assign single_value = {1{packed_struct_consts::B}};
    assign wider_rhs = {packed_struct_consts::B, packed_struct_consts::A,
                        packed_struct_consts::B};

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) paired_q <= '0;
        else paired_q <= {repeated_value[1], repeated_value[0], descending[1], descending[0],
                          ascending[0], ascending[1]} ^ {24{mask}};
    end

    always_ff @(posedge clk)
        resized_q <= {single_value[0], wider_rhs[1], wider_rhs[0]} ^ {12{mask}};

    always_ff @(posedge clk) begin
        selected_q <= {4'b0, {packed_struct_consts::ARR[0]}, reordered[1], reordered[0],
                       replicated[1], replicated[0], packed_struct_consts::ARR[mask],
                       packed_struct_consts::ASC[mask]};
        members_q <= {param_bits, packed_struct_consts::ARR[0].tag,
                      packed_struct_consts::S.arr[1], packed_struct_consts::ARR[mask].data[1:0],
                      packed_struct_consts::U[0], packed_struct_consts::U[mask],
                      packed_struct_consts::UN[2:1], packed_struct_consts::EC[0]};
        ops_q <= {A_BIT, {4{mask}},
                  2'(A_RANGE + 2'b01),
                  (packed_struct_consts::V[1] == mask),
                  ~A_INDEXED,
                  (packed_struct_consts::V[2'(mask)+:1] << mask),
                  (mask ? A_RANGE : 2'b11)};
    end
endmodule
