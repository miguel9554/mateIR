typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
module pst_struct (input w_t p, output w_t r);
    assign r = w_t'(~p);
endmodule
module pst_vec (input logic [3:0] p, output logic [3:0] r);
    assign r = ~p;
endmodule
module pst_unpacked (input logic [7:0] p [2], output logic [7:0] r [2]);
    assign r[0] = ~p[0];
    assign r[1] = p[1] ^ 8'h5a;
endmodule
module pst_array (input w_t [1:0] p, output w_t [1:0] r);
    assign r = ~p;
endmodule
module pst_narrow (input logic [3:0] p, output logic signed [3:0] r);
    assign r = ~p;
endmodule
module pst_wide (input logic [11:0] p, output logic [11:0] r);
    assign r = ~p;
endmodule
module pst_split (input logic [7:0] p, output logic [3:0] r [2]);
    assign r[0] = p[3:0];
    assign r[1] = p[7:4];
endmodule
module port_select_targets (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [127:0] q,
    output logic [127:0] plain_q
);
    logic [127:0] o;
    // Struct outputs onto member and element paths.
    typedef struct packed { w_t f; logic [7:0] g; } v_t;
    v_t v;
    w_t arr [2];
    w_t [1:0] pa;
    n_t n [2];
    pst_struct u_member (.p(w_t'(d[7:0])), .r(v.f));
    assign v.g = d[15:8];
    pst_struct u_e1 (.p(w_t'(d[7:0])), .r(arr[1]));
    pst_struct u_e0 (.p(w_t'(d[15:8])), .r(arr[0]));
    pst_struct u_p1 (.p(w_t'(d[23:16])), .r(pa[1]));
    pst_struct u_p0 (.p(w_t'(d[31:24])), .r(pa[0]));
    pst_struct u_n1 (.p(arr[1]), .r(n[1].h));
    pst_struct u_n0 (.p(pa[0]), .r(n[0].h));
    assign n[0].l = d[7:0];
    assign n[1].l = d[15:8];

    // Vector outputs onto bit ranges of a struct, one crossing fields.
    w_t s, crs;
    pst_vec u_lo (.p(d[3:0]), .r(s[3:0]));
    pst_vec u_hi (.p(d[7:4]), .r(s[7:4]));
    pst_vec u_cross (.p(d[3:0]), .r(crs[5:2]));
    assign crs[1:0] = d[9:8];
    assign crs[7:6] = d[11:10];

    // Struct outputs onto vector and struct ranges.
    logic [15:0] vec;
    logic [7:0] el [2];
    n_t nr;
    pst_struct u_vec (.p(w_t'(d[7:0])), .r(vec[11:4]));
    pst_struct u_el (.p(w_t'(d[15:8])), .r(el[1]));
    assign vec[3:0] = d[3:0];
    assign vec[15:12] = d[7:4];
    assign el[0] = d[23:16];
    pst_struct u_nr (.p(w_t'(d[7:0])), .r(nr[11:4]));
    assign nr[3:0] = d[11:8];
    assign nr[15:12] = d[15:12];

    // Unpacked slices on input and output ports.
    logic [7:0] in_a [4];
    logic [7:0] in_d [3:0];
    logic [7:0] mem_a [4];
    logic [7:0] mem_d [3:0];
    assign in_a[0] = d[7:0], in_a[1] = d[15:8], in_a[2] = d[23:16], in_a[3] = d[31:24];
    assign in_d[0] = d[7:0], in_d[1] = d[15:8], in_d[2] = d[23:16], in_d[3] = d[31:24];
    pst_unpacked u_ua (.p(in_a[1:2]), .r(mem_a[1:2]));
    pst_unpacked u_ud (.p(in_d[1+:2]), .r(mem_d[2-:2]));
    assign mem_a[0] = d[7:0], mem_a[3] = d[15:8];
    assign mem_d[0] = d[23:16], mem_d[3] = d[31:24];

    // Struct-array ranges, including a one-element range as a single struct.
    w_t [3:0] sin, sout;
    w_t [3:0] one_out;
    assign sin = d;
    pst_array u_arr (.p(sin[2:1]), .r(sout[3:2]));
    assign sout[1:0] = sin[3:2];
    pst_struct u_one (.p(sin[2:2]), .r(one_out[2:2]));
    assign one_out[1:0] = d[23:8];
    assign one_out[3] = d[31:24];

    // Narrower and wider vector ports onto struct elements convert as assignments do.
    /* verilator lint_off WIDTHEXPAND */
    /* verilator lint_off WIDTHTRUNC */
    w_t narrow [2];
    pst_narrow u_nar (.p(d[3:0]), .r(narrow[0]));
    pst_wide u_wid (.p(d[11:0]), .r(narrow[1]));
    logic [3:0] grid [2][2];
    pst_split u_split (.p(d[7:0]), .r(grid[1]));
    assign {grid[0][0], grid[0][1]} = d[15:8];
    /* verilator lint_on WIDTHEXPAND */
    /* verilator lint_on WIDTHTRUNC */

    assign o[63:0] = 64'({narrow[1], narrow[0], grid[0][0], grid[0][1], grid[1][0], grid[1][1]}) ^ {arr[1], arr[0], pa, n[1], n[0]} ^ 64'({v, s, crs});
    assign o[127:64] = {vec, el[1], el[0], nr, sout[3:2]}
                     ^ {mem_a[0], mem_a[1], mem_a[2], mem_a[3], mem_d[0], mem_d[1], mem_d[2], mem_d[3]}
                     ^ 64'({one_out, sout[1:0]});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
