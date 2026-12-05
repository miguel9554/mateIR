/* verilator lint_off ASCRANGE */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
// Submodule outputs connected to selected targets: bit, range, indexed part-select,
// chained select, struct member, unpacked element then packed. Offset and ascending dims.
// Several submodule outputs drive disjoint slices of each target.
module ps_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = ~d;
endmodule

module output_port_select_targets (
    input wire clk,
    input wire rst_n,
    input wire [63:0] in,
    output reg [7:0] o_vd,
    output reg [7:0] o_vo,
    output reg [7:0] o_va,
    output reg [7:0] o_vp,
    output reg [7:0] o_vi,
    output reg [31:0] o_v3,
    output reg [15:0] o_v5,
    output reg [15:0] o_va2,
    output reg [15:0] o_s,
    output reg [23:0] o_s2,
    output reg [31:0] o_m,
    output reg [31:0] o_mo
);
    localparam P = 2;
    typedef struct packed { logic [7:0] f; logic [3:0] g; logic [3:0] h; } s_t;
    typedef struct packed { logic [3:0][3:0] a; logic [7:0] b; } s2_t;
    reg [63:0] r_in;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) r_in <= 64'h0; else r_in <= in;
    wire [255:0] big = {r_in, ~r_in, {r_in[31:0], r_in[63:32]}, r_in ^ 64'h9E3779B97F4A7C15};
    logic [7:0] vd;
    logic [11:4] vo;
    logic [0:7] va;
    logic [7:0] vp;
    logic [11:4] vi;
    logic [3:0][7:0] v3;
    logic [5:2][3:0] v5;
    logic [0:3][3:0] va2;
    s_t s;
    s2_t s2;
    logic [7:0] m [0:3];
    logic [7:0] mo [4:7];
    ps_child #(.W(4)) u0(.d(big[0+:4]), .q(vd[7:4]));
    ps_child #(.W(4)) u1(.d(big[4+:4]), .q(vd[3:0]));
    ps_child #(.W(4)) u2(.d(big[8+:4]), .q(vo[11:8]));
    ps_child #(.W(2)) u3(.d(big[12+:2]), .q(vo[7:6]));
    ps_child #(.W(1)) u4(.d(big[14+:1]), .q(vo[5]));
    ps_child #(.W(1)) u5(.d(big[15+:1]), .q(vo[4]));
    ps_child #(.W(4)) u6(.d(big[16+:4]), .q(va[0:3]));
    ps_child #(.W(1)) u7(.d(big[20+:1]), .q(va[4]));
    ps_child #(.W(3)) u8(.d(big[21+:3]), .q(va[5+:3]));
    ps_child #(.W(4)) u9(.d(big[24+:4]), .q(vp[7-:4]));
    ps_child #(.W(2)) u10(.d(big[28+:2]), .q(vp[P+1:P]));
    ps_child #(.W(2)) u11(.d(big[30+:2]), .q(vp[0+:2]));
    ps_child #(.W(2)) u12(.d(big[32+:2]), .q(vi[8+:2]));
    ps_child #(.W(2)) u13(.d(big[34+:2]), .q(vi[11-:2]));
    ps_child #(.W(4)) u14(.d(big[36+:4]), .q(vi[7:4]));
    ps_child #(.W(8)) u15(.d(big[40+:8]), .q(v3[3]));
    ps_child #(.W(8)) u16(.d(big[48+:8]), .q(v3[2:1][2]));
    ps_child #(.W(8)) u17(.d(big[56+:8]), .q(v3[2:1][1]));
    ps_child #(.W(4)) u18(.d(big[64+:4]), .q(v3[0][7:4]));
    ps_child #(.W(1)) u19(.d(big[68+:1]), .q(v3[0][3]));
    ps_child #(.W(3)) u20(.d(big[69+:3]), .q(v3[0][2:0]));
    ps_child #(.W(8)) u21(.d(big[72+:8]), .q(v5[5:4]));
    ps_child #(.W(4)) u22(.d(big[80+:4]), .q(v5[3]));
    ps_child #(.W(2)) u23(.d(big[84+:2]), .q(v5[2][3:2]));
    ps_child #(.W(2)) u24(.d(big[86+:2]), .q(v5[2][1:0]));
    ps_child #(.W(8)) u25(.d(big[88+:8]), .q(va2[0:1]));
    ps_child #(.W(4)) u26(.d(big[96+:4]), .q(va2[2]));
    ps_child #(.W(2)) u27(.d(big[100+:2]), .q(va2[3][3:2]));
    ps_child #(.W(2)) u28(.d(big[102+:2]), .q(va2[3][1:0]));
    ps_child #(.W(4)) u29(.d(big[104+:4]), .q(s.f[7:4]));
    ps_child #(.W(4)) u30(.d(big[108+:4]), .q(s.f[3:0]));
    ps_child #(.W(4)) u31(.d(big[112+:4]), .q(s.g));
    ps_child #(.W(1)) u32(.d(big[116+:1]), .q(s.h[3]));
    ps_child #(.W(3)) u33(.d(big[117+:3]), .q(s.h[2:0]));
    ps_child #(.W(4)) u34(.d(big[120+:4]), .q(s2.a[3]));
    ps_child #(.W(4)) u35(.d(big[124+:4]), .q(s2.a[2:1][2]));
    ps_child #(.W(4)) u36(.d(big[128+:4]), .q(s2.a[2:1][1]));
    ps_child #(.W(2)) u37(.d(big[132+:2]), .q(s2.a[0][3:2]));
    ps_child #(.W(2)) u38(.d(big[134+:2]), .q(s2.a[0][1:0]));
    ps_child #(.W(4)) u39(.d(big[136+:4]), .q(s2.b[7:4]));
    ps_child #(.W(4)) u40(.d(big[140+:4]), .q(s2.b[3:0]));
    ps_child #(.W(4)) u41(.d(big[144+:4]), .q(m[0][7:4]));
    ps_child #(.W(4)) u42(.d(big[148+:4]), .q(m[0][3:0]));
    ps_child #(.W(8)) u43(.d(big[152+:8]), .q(m[1]));
    ps_child #(.W(4)) u44(.d(big[160+:4]), .q(m[2][7:4]));
    ps_child #(.W(1)) u45(.d(big[164+:1]), .q(m[2][3]));
    ps_child #(.W(3)) u46(.d(big[165+:3]), .q(m[2][2:0]));
    ps_child #(.W(4)) u47(.d(big[168+:4]), .q(m[3][3:0]));
    ps_child #(.W(4)) u48(.d(big[172+:4]), .q(m[3][7:4]));
    ps_child #(.W(4)) u49(.d(big[176+:4]), .q(mo[5][3:0]));
    ps_child #(.W(4)) u50(.d(big[180+:4]), .q(mo[5][7:4]));
    ps_child #(.W(8)) u51(.d(big[184+:8]), .q(mo[4]));
    ps_child #(.W(4)) u52(.d(big[192+:4]), .q(mo[6][3:0]));
    ps_child #(.W(4)) u53(.d(big[196+:4]), .q(mo[6][7:4]));
    ps_child #(.W(8)) u54(.d(big[200+:8]), .q(mo[7]));

    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_vd <= 0; else o_vd <= vd;
    always @(posedge clk) o_vo <= vo;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_va <= 0; else o_va <= va;
    always @(posedge clk) o_vp <= vp;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_vi <= 0; else o_vi <= vi;
    always @(posedge clk) o_v3 <= v3;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_v5 <= 0; else o_v5 <= v5;
    always @(posedge clk) o_va2 <= va2;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_s <= 0; else o_s <= s;
    always @(posedge clk) o_s2 <= s2;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) o_m <= 0; else o_m <= {m[3],m[2],m[1],m[0]};
    always @(posedge clk) o_mo <= {mo[7],mo[6],mo[5],mo[4]};
endmodule
