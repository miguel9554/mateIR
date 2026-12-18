package struct_array_member_writes_pkg;
    typedef struct { logic [7:0] lane [2]; } data_t;
endpackage

interface member_writes_if;
    struct_array_member_writes_pkg::data_t data;
endinterface

module struct_array_member_writes (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [47:0] o_grid, o_rows, o_cast,
    output logic [15:0] o_bus
);
    typedef struct { logic [7:0] m [2][3]; } grid_t;
    typedef struct { logic [7:0] m [3]; } row_t;
    typedef struct { logic [3:0] e [4:2]; } hi_t;
    typedef struct { logic [3:0] e [2:4]; } lo_t;
    typedef logic [11:0] stream_t;

    // Member declared directly as 2-D: written and read element by element.
    grid_t g;
    always_comb begin
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 3; j++)
                g.m[i][j] = d + 8'(8'h11 * (i * 3 + j + 1));
    end

    // Writes to a[j].m[i].
    row_t rows [2];
    always_comb begin
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 3; i++)
                rows[j].m[i] = ~d + 8'(8'h0B * (j * 3 + i + 1));
    end

    // Element write through an interface member.
    member_writes_if bus();
    always_comb begin
        for (int i = 0; i < 2; i++)
            bus.data.lane[i] = d ^ 8'(8'h35 * (i + 1));
    end

    // Bit-stream casts, both directions, first element in the MSBs.
    stream_t s_in, s_hi, s_lo;
    assign s_in = {d[3:0], d[3:0] + 4'h1, d[3:0] + 4'h2};
    hi_t h_from_bits, h_built;
    lo_t l_from_bits, l_built;
`ifdef VERILATOR
    // Reference side cannot cast bits to an unpacked struct: spell out the stream.
    assign h_from_bits.e[4] = s_in[11:8];
    assign h_from_bits.e[3] = s_in[7:4];
    assign h_from_bits.e[2] = s_in[3:0];
    assign l_from_bits.e[2] = s_in[11:8];
    assign l_from_bits.e[3] = s_in[7:4];
    assign l_from_bits.e[4] = s_in[3:0];
    assign s_hi = {h_built.e[4], h_built.e[3], h_built.e[2]};
    assign s_lo = {l_built.e[2], l_built.e[3], l_built.e[4]};
`else
    assign h_from_bits = hi_t'(s_in);
    assign l_from_bits = lo_t'(s_in);
    assign s_hi = stream_t'(h_built);
    assign s_lo = stream_t'(l_built);
`endif
    always_comb begin
        h_built.e[4] = ~d[7:4];
        h_built.e[3] = d[7:4] + 4'h3;
        h_built.e[2] = d[7:4] ^ 4'h6;
        l_built.e[2] = d[7:4] + 4'h9;
        l_built.e[3] = ~d[3:0];
        l_built.e[4] = d[3:0] ^ 4'hC;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_grid <= '0;
            o_rows <= '0;
            o_bus <= '0;
            o_cast <= '0;
        end else begin
            o_grid <= {g.m[0][0], g.m[0][1], g.m[0][2], g.m[1][0], g.m[1][1], g.m[1][2]};
            o_rows <= {rows[0].m[0], rows[0].m[1], rows[0].m[2], rows[1].m[0], rows[1].m[1], rows[1].m[2]};
            o_bus <= {bus.data.lane[0], bus.data.lane[1]};
            o_cast <= {h_from_bits.e[4], h_from_bits.e[3], h_from_bits.e[2],
                       l_from_bits.e[2], l_from_bits.e[3], l_from_bits.e[4], s_hi, s_lo};
        end
    end
endmodule
