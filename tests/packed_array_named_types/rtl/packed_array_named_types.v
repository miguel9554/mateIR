package pan_pkg;
    typedef logic [3:0] nib_t;
    typedef enum logic [1:0] {S_A = 2'd0, S_B = 2'd1, S_C = 2'd2, S_D = 2'd3} state_e;
    typedef nib_t [1:0] byte_t;        // typedef of a packed-array typedef: 8 bits
    typedef nib_t [1:0][1:0] word_t;   // 16 bits
    typedef nib_t arr_t [3];           // unpacked dims carried by the typedef
endpackage

module packed_array_named_types (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] din,
    input  wire [1:0]  sel,
    input  wire [0:0]  sel2,
    output reg  [7:0]  pair_q,
    output reg  [7:0]  state_q,
    output reg  [3:0]  pick_q,
    output reg  [1:0]  state_pick_q,
    output reg  [15:0] word_q,
    output reg  [3:0]  bit_q,
    output reg  [11:0] arr_q,
    output reg  [23:0] arr2_q,
    output reg         is_c_q,
    output reg  [3:0]  mod_q
);
    import pan_pkg::*;

    // module-scope enum typedef carrying unpacked dims
    typedef enum logic [1:0] {M_A = 2'd0, M_B = 2'd1, M_C = 2'd2, M_D = 2'd3} st_arr_t [2];
    st_arr_t mst;

    // `T [p]` on a typedef of an integer vector
    nib_t [1:0] pair;
    // `T [p]` on an enum
    state_e [3:0] states;
    // packed dims on a typedef that already has packed dims
    byte_t [1:0] quad;
    word_t wd;
    // typedef unpacked dims, and prepending unpacked dims in front of them
    arr_t arr;
    arr_t arr2 [2];

    always_comb begin
        pair = din[7:0];
        states = din[15:8];
        quad = din;
        wd = {din[7:0], din[15:8]};
        arr[0] = din[3:0];
        arr[1] = din[7:4];
        arr[2] = din[11:8];
        mst[0] = M_B;
        mst[1] = din[0] ? M_C : M_D;
        arr2[0][0] = din[3:0];
        arr2[0][1] = din[7:4];
        arr2[0][2] = din[11:8];
        arr2[1][0] = din[15:12];
        arr2[1][1] = din[3:0] ^ din[7:4];
        arr2[1][2] = din[11:8] ^ din[15:12];
    end

    // flops with async reset
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            pair_q       <= 8'd0;
            state_q      <= 8'd0;
            pick_q       <= 4'd0;
            state_pick_q <= 2'd0;
            is_c_q       <= 1'b0;
        end else begin
            pair_q       <= pair;
            state_q      <= states;
            pick_q       <= {3'b0, pair[1][sel]};
            state_pick_q <= states[2];
            is_c_q       <= (states[1] == S_C) | (states[3] == S_A);
        end
    end

    // flops without async reset
    always_ff @(posedge clk) begin
        word_q <= {wd[1], wd[0]};
        bit_q  <= {quad[1][1][3], quad[1][0][0], quad[0][1][2], pair[0][1]};
        arr_q  <= {arr[2], arr[1], arr[0]};
        mod_q  <= {mst[1], mst[0]};
        arr2_q <= {arr2[1][2], arr2[1][1], arr2[1][0], arr2[0][2], arr2[0][1], arr2[0][0]};
    end
endmodule
