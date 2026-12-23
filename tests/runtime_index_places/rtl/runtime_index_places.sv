/* verilator lint_off ASCRANGE */
module runtime_index_places (
    input logic clk, rst_n,
    input logic [31:0] d,
    output logic [63:0] q,
    output logic [31:0] free_q
);
    typedef struct packed { logic [3:0] a, b; } word_t;
    typedef struct packed { logic [0:3][3:0] words; } group_t;
    typedef union packed { logic [15:0] raw; word_t [1:0] words; } word_pair_view_t;
    typedef union packed { logic [7:0] raw; word_t word; } word_view_t;
    word_t v [0:1];
    word_t sp;
    group_t g [0:1];
    word_pair_view_t u, u_q;
    word_view_t ua [0:1];
    logic [7:0] mem [4:6], pair [1:0], selected [1:0];
    logic [7:0] nested [0:1][3:0];
    logic [1:0][7:0] x;
    logic [3:0][7:0] packed_desc;
    logic [4:7][7:0] packed_asc;
    logic [3:-2] negative_base, unsigned_base;
    word_t state [0:1];
    logic i;
    logic [2:0] up, down;
    logic [1:0] j;
    logic [2:0] field_base;
    logic signed [2:0] negative_index;
    assign i = d[16];
    assign up = 3'd4 + {2'b0, i};
    assign down = 3'd6 - {2'b0, i};
    assign j = d[19:18];
    assign field_base = 3'd2 + {2'b0, i};
    assign negative_index = i ? -3'sd1 : -3'sd2;

    always_comb begin
        v = '{d[7:0], d[15:8]};
        v[i] = d[31:24];
        v[i].a = d[23:20];
        v[i][3:0] = d[15:12];
        u = '0;
        u.words[i] = v[i];
        g = '{d[15:0], d[31:16]};
        g[i].words[j] = d[3:0];
        x = d[15:0];
        x[i][{1'b0, j}] = d[20];
        sp = d[7:0];
        sp[field_base +: 3] = d[22:20];
        sp[field_base] = d[25];
        packed_desc = d;
        packed_desc[1 + {1'b0, i} -: 2] = d[15:0];
        packed_asc = d;
        packed_asc[up +: 2] = d[31:16];
        negative_base = d[5:0];
        negative_base[negative_index +: 2] = d[7:6];
        unsigned_base = d[13:8];
        unsigned_base[{2'b0, i} +: 2] = d[15:14];
        mem = '{d[7:0], d[15:8], d[23:16]};
        pair = '{d[31:24], d[23:16]};
        for (int n = 0; n < 2; n++)
            for (int k = 0; k < 4; k++) nested[n][k] = d[7:0];
        nested[i][3:2] = pair;
        mem[up] = d[31:24];
`ifdef VERILATOR
        case (up)
            4: mem[4:5] = pair;
            5: mem[5:6] = pair;
            default: ;
        endcase
        case (down)
            5: selected = mem[4:5];
            6: selected = mem[5:6];
            default: selected = '{default: 'x};
        endcase
`else
        mem[up +: 2] = pair;
        selected = mem[down -: 2];
`endif
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state[0] <= 0;
            state[1] <= 0;
            ua[0] <= 0;
            ua[1] <= 0;
            u_q <= 0;
            q <= 0;
        end else begin
            if (d[17]) state[i] <= d[7:0];
            else if (d[27]) state[i].a <= d[3:0];
            if (d[17]) ua[i].word <= v[i];
            if (d[27]) u_q.words[i] <= v[i];
            q <= {state[0], state[1], v[i].a, v[0].b, v[1].b,
                  g[i].words[j], 4'b0, sp[field_base], sp[field_base +: 3],
                  selected[1], selected[0], x[i][{1'b0, j}], 7'b0};
        end
    end
    always_ff @(posedge clk)
        free_q <= packed_asc ^ packed_desc ^ {12'b0, negative_base, unsigned_base, nested[i][3]}
                  ^ {u.raw ^ u_q.raw, ua[0].raw, ua[1].raw};
endmodule
