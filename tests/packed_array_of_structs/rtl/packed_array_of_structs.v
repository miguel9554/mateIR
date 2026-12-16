/* verilator lint_off ASCRANGE */
package pas_pkg;
    typedef struct packed {
        logic       done;
        logic [1:0] code;
    } rsp_t;
    typedef struct packed {
        logic [1:0]  hdr;
        rsp_t [0:1]  arr;
        logic        t;
    } outer_t;
endpackage

module packed_array_of_structs (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [11:0] din,
    input  wire [0:0]  sel,
    output reg  [5:0]  a_q,
    output reg  [5:0]  b_q,
    output reg  [5:0]  vec_q,
    output reg  [2:0]  pick_q,
    output reg  [5:0]  pat_q,
    output reg  [5:0]  dflt_q,
    output reg  [5:0]  lp_q,
    output reg  [5:0]  lpd_q,
    output reg  [1:0]  lp1_code_q,
    output reg  [1:0]  done_q,
    output reg  [8:0]  o1_q,
    output reg  [8:0]  o2_q,
    output reg  [8:0]  o3_q,
    output reg  [17:0] z1_q,
    output reg  [17:0] z2_q,
    output reg  [5:0]  nz_q,
    output reg  [2:0]  c3_q,
    output reg  [2:0]  c4_q
);
    import pas_pkg::*;

    localparam rsp_t [1:0] LP  = '{3'b101, 3'b010};
    localparam rsp_t [1:0] LPD = '{default: 3'b011};

    localparam logic [2:0] C3 = LP[1];
    localparam rsp_t [0:1] LPA = '{3'b101, 3'b010};
    localparam logic [2:0] C4 = LPA[1];

    outer_t     o1, o2, o3;
    rsp_t [1:0] z1 [3];
    rsp_t [1:0] z2 [3];
    rsp_t [3:2] nz;
    rsp_t       s;
    rsp_t [1:0] cmb;
    rsp_t [1:0] cmb2;
    rsp_t [1:0] pat;
    rsp_t [1:0] dflt;
    rsp_t [1:0] pat2;
    logic [5:0] vec_from_x;
    rsp_t [1:0] af;
    rsp_t [1:0] nf;
    logic [5:0] a$q;
    assign a$q = af;

    always_comb begin
        s.done = din[0];
        s.code = din[2:1];
        cmb = din[5:0];                 // whole vector -> struct array
        cmb2[1].done = din[6];          // element field write
        cmb2[1].code = din[8:7];
        cmb2[0] = s;                    // whole struct element write
        pat  = '{s, LP[0]};
        dflt = '{default: s};
        pat2 = '{3'b110, s};            // integral literal item + struct item
        o1 = '{hdr: 2'b10, arr: 6'h2A, t: 1'b1};
        o2 = '{default: 1};
        o3 = '{hdr: din[1:0], arr: din[8:3], t: din[9]};
        z1 = '{default: 6'd3};
        z2 = '{default: '{default: 3'd3}};
        nz = din[5:0];
        vec_from_x = cmb;               // struct array -> vector
    end

    // flops with async reset
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            a_q        <= 6'd0;
            lp_q       <= 6'd0;
            lpd_q      <= 6'd0;
            lp1_code_q <= 2'd0;
            pick_q     <= 3'd0;
            af         <= 6'd0;
        end else begin
            af[1].done <= din[9];
            af[1].code <= din[11:10];
            af[0]      <= s;
            a_q        <= a$q;
            lp_q       <= LP;
            lpd_q      <= LPD;
            lp1_code_q <= LP[1].code;
            pick_q     <= cmb2[sel];
        end
    end

    // flops without async reset
    always_ff @(posedge clk) begin
        nf[1]      <= cmb[0];
        nf[0].done <= din[3];
        nf[0].code <= din[5:4];
        b_q        <= nf;
        vec_q      <= vec_from_x;
        pat_q      <= pat;
        dflt_q     <= dflt ^ pat2;
        done_q     <= {cmb2[1].done, cmb2[0].done};
        o1_q       <= o1;
        o2_q       <= o2;
        o3_q       <= o3;
        z1_q       <= {z1[2], z1[1], z1[0]};
        z2_q       <= {z2[2], z2[1], z2[0]};
        nz_q       <= {nz[2], nz[3]};
        c3_q       <= C3;
        c4_q       <= C4;
    end
endmodule
