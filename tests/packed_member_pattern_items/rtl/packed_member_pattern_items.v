/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
package pmpi_pkg;
    typedef struct packed {
        logic       done;
        logic [1:0] code;
    } rsp_t;
    typedef struct packed {
        logic  a;
        rsp_t  in;
    } nest_t;
    typedef struct packed {
        logic        h;
        rsp_t [1:0]  arr;
    } wrap_t;
endpackage

module packed_member_pattern_items (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [5:0]  din,
    output reg  [3:0]  n_named_q,
    output reg  [3:0]  n_pos_q,
    output reg  [3:0]  n_def_q,
    output reg  [3:0]  n_dyn_q,
    output reg  [5:0]  ud_def_q,
    output reg  [5:0]  ud_dyn_q,
    output reg  [11:0] ud2_def_q,
    output reg  [11:0] ud2_dyn_q,
    output reg  [6:0]  w_def_q,
    output reg  [6:0]  w_named_q,
    output reg  [6:0]  w_dyn_q,
    output reg  [3:0]  lp_named_q,
    output reg  [3:0]  lp_pos_q,
    output reg  [3:0]  lp_def_q,
    output reg  [5:0]  lp_ud_q,
    output reg  [11:0] lp_ud2_q,
    output reg  [6:0]  lp_w_q
);
    import pmpi_pkg::*;

    localparam nest_t LP_NAMED = '{a: 1'b1, in: 3'b110};
    localparam nest_t LP_POS   = '{1'b1, 3'b110};
    localparam nest_t LP_DEF   = '{default: 3'b110};
    localparam rsp_t  LP_UD  [2]    = '{default: 3'b110};
    localparam rsp_t  LP_UD2 [2][2] = '{default: '{default: 3'b001}};
    localparam wrap_t LP_W   = '{default: 3'b110};

    nest_t n_named, n_pos, n_def, n_dyn;
    rsp_t  ud_def  [2];
    rsp_t  ud_dyn  [2];
    rsp_t  ud2_def [2][2];
    rsp_t  ud2_dyn [2][2];
    wrap_t w_def, w_named, w_dyn;
    rsp_t  lp_ud2_v [2][2];

    always_comb begin
        lp_ud2_v = LP_UD2;
        n_named = '{a: 1'b1, in: 3'b110};
        n_pos   = '{1'b1, 3'b110};
        n_def   = '{default: 3'b110};
        n_dyn   = '{a: din[0], in: din[3:1]};
        ud_def  = '{default: 3'b110};
        ud_dyn  = '{default: din[2:0]};
        ud2_def = '{default: '{default: 3'b001}};
        ud2_dyn = '{default: '{default: din[5:3]}};
        w_def   = '{default: 3'b110};
        w_named = '{h: 1'b1, arr: 6'b001110};
        w_dyn   = '{default: din[2:0]};
    end

    // flops with async reset
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            n_named_q  <= 4'd0;
            n_pos_q    <= 4'd0;
            n_def_q    <= 4'd0;
            n_dyn_q    <= 4'd0;
            ud_def_q   <= 6'd0;
            ud_dyn_q   <= 6'd0;
            ud2_def_q  <= 12'd0;
            ud2_dyn_q  <= 12'd0;
            w_def_q    <= 7'd0;
            w_named_q  <= 7'd0;
            w_dyn_q    <= 7'd0;
        end else begin
            n_named_q  <= n_named;
            n_pos_q    <= n_pos;
            n_def_q    <= n_def;
            n_dyn_q    <= n_dyn;
            ud_def_q   <= {ud_def[0], ud_def[1]};
            ud_dyn_q   <= {ud_dyn[0], ud_dyn[1]};
            ud2_def_q  <= {ud2_def[0][0], ud2_def[0][1], ud2_def[1][0], ud2_def[1][1]};
            ud2_dyn_q  <= {ud2_dyn[0][0], ud2_dyn[0][1], ud2_dyn[1][0], ud2_dyn[1][1]};
            w_def_q    <= w_def;
            w_named_q  <= w_named;
            w_dyn_q    <= w_dyn;
        end
    end

    // flops without async reset
    always_ff @(posedge clk) begin
        lp_named_q <= LP_NAMED;
        lp_pos_q   <= LP_POS;
        lp_def_q   <= LP_DEF;
        lp_ud_q    <= {LP_UD[0], LP_UD[1]};
        lp_ud2_q   <= {lp_ud2_v[0][0], lp_ud2_v[0][1], lp_ud2_v[1][0], lp_ud2_v[1][1]};
        lp_w_q     <= LP_W;
    end
endmodule
