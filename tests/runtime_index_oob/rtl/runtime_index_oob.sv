/* verilator lint_off ASCRANGE */
// Runtime writes outside, or partly outside, the declared range: bits inside the range
// are written, bits outside are not (IEEE 1800 11.5.1). Verilator wraps such indices,
// so its branch spells out the written bits.
module runtime_index_oob (
    input logic clk, rst_n,
    input logic [31:0] d,
    output logic [127:0] q,
    output logic [103:0] hold_q,
    output logic [127:0] slice_q,
    output logic [127:0] read_q
);
    typedef struct packed { logic [7:4] a; logic [3:0] b; } word_t;

    logic signed [3:0] si;
    logic [3:0] ui;
    logic e;
    logic [7:0] x;
    assign si = d[3:0];
    assign ui = d[7:4];
    assign e = d[16];
    assign x = d[15:8];

    logic [7:0] s_desc;
    logic [0:7] s_asc;
    logic [11:4] u_desc;
    logic [4:11] u_asc;
    logic [11:4] elem [0:1];
    logic [0:7] elem_asc [0:1];
    word_t v [2:3];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            s_desc <= 0;
            s_asc <= 0;
            u_desc <= 0;
            u_asc <= 0;
            elem[0] <= 0;
            elem[1] <= 0;
            elem_asc[0] <= 0;
            elem_asc[1] <= 0;
            v[2] <= 0;
            v[3] <= 0;
        end else begin
`ifdef VERILATOR
            for (int k = 0; k < 4; k++) begin
                for (int n = 0; n < 8; n++) begin
                    if (int'(si) + k == n) s_desc[n] <= x[k];
                    if (int'(si) + k == n) s_asc[n] <= x[3 - k];
                end
                for (int n = 4; n <= 11; n++) begin
                    if (int'(ui) + k == n) u_desc[n] <= x[k];
                    if (int'(ui) + k == n) u_asc[n] <= x[3 - k];
                    if (int'(ui) + k == n) elem[e][n] <= x[4 + k];
                end
                for (int n = 0; n < 8; n++)
                    if (int'(si) + k == n) elem_asc[e][n] <= x[3 - k];
            end
            for (int k = 2; k <= 3; k++) begin
                if (int'(ui) == k) v[k].a <= x[3:0];
                for (int n = 0; n < 3; n++)
                    for (int b = 4; b <= 7; b++)
                        if (int'(si) == k && int'(ui) + n == b) v[k].a[b] <= x[4 + n];
            end
`else
            s_desc[si +: 4] <= x[3:0];
            s_asc[si +: 4] <= x[3:0];
            u_desc[ui +: 4] <= x[3:0];
            u_asc[ui +: 4] <= x[3:0];
            elem[e][ui +: 4] <= x[7:4];
            elem_asc[e][si +: 4] <= x[3:0];
            v[ui].a <= x[3:0];
            v[si].a[ui +: 3] <= x[6:4];
`endif
        end
    end

    // Flop elements the index is too narrow to reach, without a reset.
    logic [1:0] hi;
    logic signed [1:0] hs;
    assign hi = d[18:17];
    assign hs = d[21:20];
    logic [7:0] unreached [1:4] = '{8'h11, 8'h22, 8'h33, 8'h44};
    logic [7:0] unreached_signed [0:3] = '{8'h55, 8'h66, 8'h77, 8'h88};
    logic [7:0] also_constant [1:4];

    always_ff @(posedge clk) begin
        if (d[22]) also_constant[4] <= d[31:24];
`ifdef VERILATOR
        for (int k = 1; k <= 4; k++) begin
            if (int'(hi) == k) unreached[k] <= x;
            if (int'(hi) == k) also_constant[k] <= x;
        end
        for (int k = 0; k <= 3; k++)
            if (int'(hs) == k) unreached_signed[k] <= x;
`else
        unreached[hi] <= x;
        also_constant[hi] <= x;
        unreached_signed[hs] <= x;
`endif
    end

    // Slices of unpacked arrays: the elements inside the range are accessed.
    logic [7:0] um_up [4:6];
    logic [7:0] um_down [6:4];
    logic [7:0] sm_up [0:3];
    logic [7:0] sm_down [3:0];
    word_t sa [4:6];
    logic [7:0] pair [1:0];
    logic [7:0] trip [0:2];
    word_t wpair [0:1];
    assign pair = '{d[31:24], d[23:16]};
    assign trip = '{d[15:8], d[23:16], d[31:24]};
    assign wpair = '{d[15:8], d[31:24]};

    // Index k of each window, counted from its leftmost element.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            for (int n = 4; n <= 6; n++) begin
                um_up[n] <= 0;
                um_down[n] <= 0;
                sa[n] <= 0;
            end
        end else begin
`ifdef VERILATOR
            for (int n = 4; n <= 6; n++) begin
                for (int k = 0; k < 2; k++) begin
                    if (int'(ui) + k == n) um_up[n] <= pair[1 - k];
                    if (int'(ui) + 1 - k == n) um_down[n] <= pair[1 - k];
                    if (int'(ui) - 1 + k == n) sa[n] <= wpair[k];
                end
            end
`else
            um_up[ui +: 2] <= pair;
            um_down[ui +: 2] <= pair;
            sa[ui -: 2] <= wpair;
`endif
        end
    end

    always_ff @(posedge clk) begin
`ifdef VERILATOR
        for (int n = 0; n <= 3; n++) begin
            for (int k = 0; k < 3; k++) begin
                if (int'(si) - 2 + k == n) sm_up[n] <= trip[k];
                if (int'(si) + 2 - k == n) sm_down[n] <= trip[k];
            end
        end
`else
        sm_up[si -: 3] <= trip;
        sm_down[si +: 3] <= trip;
`endif
    end

    // Reads: only elements inside the range are compared.
    logic [7:0] r_up [1:0];
    logic [7:0] r_down [1:0];
    logic [7:0] r_signed [0:2];
    logic [7:0] r_signed_down [0:2];
    word_t r_struct [0:1];
    logic [7:0] m_up [1:0];
    logic [7:0] m_down [1:0];
    logic [7:0] m_signed [0:2];
    logic [7:0] m_signed_down [0:2];
    logic [7:0] m_struct [0:1];
`ifdef VERILATOR
    always_comb begin
        for (int k = 0; k < 2; k++) begin
            r_up[1 - k] = 0;
            r_down[1 - k] = 0;
            r_struct[k] = 0;
            for (int n = 4; n <= 6; n++) begin
                if (int'(ui) + k == n) r_up[1 - k] = um_up[n];
                if (int'(ui) + 1 - k == n) r_down[1 - k] = um_down[n];
                if (int'(ui) - 1 + k == n) r_struct[k] = sa[n];
            end
        end
        for (int k = 0; k < 3; k++) begin
            r_signed[k] = 0;
            r_signed_down[k] = 0;
            for (int n = 0; n <= 3; n++) begin
                if (int'(si) - 2 + k == n) r_signed[k] = sm_up[n];
                if (int'(si) + 2 - k == n) r_signed_down[k] = sm_down[n];
            end
        end
    end
`else
    assign r_up = um_up[ui +: 2];
    assign r_down = um_down[ui +: 2];
    assign r_struct = sa[ui -: 2];
    assign r_signed = sm_up[si -: 3];
    assign r_signed_down = sm_down[si +: 3];
`endif

    function automatic logic inside_range(int index, int low, int high);
        return index >= low && index <= high;
    endfunction

    always_comb begin
        for (int k = 0; k < 2; k++) begin
            m_up[1 - k] = inside_range(int'(ui) + k, 4, 6) ? r_up[1 - k] : 8'h0;
            m_down[1 - k] = inside_range(int'(ui) + 1 - k, 4, 6) ? r_down[1 - k] : 8'h0;
            m_struct[k] = inside_range(int'(ui) - 1 + k, 4, 6) ? r_struct[k] : 8'h0;
        end
        for (int k = 0; k < 3; k++) begin
            m_signed[k] = inside_range(int'(si) - 2 + k, 0, 3) ? r_signed[k] : 8'h0;
            m_signed_down[k] = inside_range(int'(si) + 2 - k, 0, 3) ? r_signed_down[k] : 8'h0;
        end
    end

    assign slice_q = {um_up[4], um_up[5], um_up[6], um_down[4], um_down[5], um_down[6],
                      sm_up[0] ^ sm_up[1], sm_up[2], sm_up[3], sm_down[0] ^ sm_down[1],
                      sm_down[2], sm_down[3], sa[4], sa[5], sa[6], sm_up[1] ^ sm_down[1]};
    always_ff @(posedge clk)
        read_q <= {m_up[1], m_up[0], m_down[1], m_down[0], m_signed[0], m_signed[1],
                   m_signed[2], m_signed_down[0], m_signed_down[1], m_signed_down[2],
                   m_struct[0], m_struct[1], 32'b0};

    assign q = {s_desc, s_asc, u_desc, u_asc, elem[0], elem[1], elem_asc[0], elem_asc[1],
                v[2], v[3], 48'b0};
    assign hold_q = {unreached[1], unreached[2], unreached[3], unreached[4],
                     unreached_signed[0], unreached_signed[1], unreached_signed[2],
                     unreached_signed[3], also_constant[1], also_constant[2], also_constant[3],
                     also_constant[4], 8'b0};
endmodule
