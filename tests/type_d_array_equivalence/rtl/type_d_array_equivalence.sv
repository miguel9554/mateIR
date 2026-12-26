package type_d_array_types;
    typedef logic [7:0] vecs_t [1:2];
    typedef struct packed {logic [3:0] hi, lo;} byte_t;
    typedef byte_t bytes_t [5:4];
endpackage

module type_d_array_relay import type_d_array_types::*; #(
    parameter vecs_t P = '{8'h00, 8'h11}
)(input vecs_t in, output vecs_t out);
    assign out[1] = in[1] ^ P[1];
    assign out[2] = in[2] ^ P[2];
endmodule

module type_d_array_equivalence(input logic clk, rst_n, input logic [15:0] x,
                                output logic [48:0] y, z,
                                output logic [33:0] chosen);
    import type_d_array_types::*;
    localparam bytes_t P = '{8'h12, 8'h34};
    localparam vecs_t V = '{8'h12, 8'h34};
    typedef struct {vecs_t row;} record_t;
    vecs_t row, selected;
    bytes_t bytes_in, bytes_out;
    record_t box, picked;
    // A [0:0] element is equivalent to a scalar one; a ?: arm may be a named array numbered
    // unlike the target slice.
    typedef logic [0:0] bits_t [1:2];
    localparam bits_t O = '{1'b1, 1'b0};
    localparam logic S [3:4] = '{1'b1, 1'b0};
    bits_t ones;
    logic flags [3:4];
    logic [7:0] named [0:1], wide [0:3];
    assign ones[1] = x[2];
    assign ones[2] = x[9];
    assign named[0] = x[11:4];
    assign named[1] = x[13:6];
    assign bytes_in = '{x[15:8], x[7:0]};
`ifdef VERILATOR
    // Spell out the positional array copy for the reference simulator.
    assign row[1] = bytes_in[5];
    assign row[2] = bytes_in[4];
    localparam bit MATCH = 1'b1;
    assign flags[3] = ones[1];
    assign flags[4] = ones[2];
    always_comb begin
        wide[0] = 0;
        wide[3] = 0;
        wide[1] = x[3] ? named[0] : x[7:0];
        wide[2] = x[3] ? named[1] : x[15:8];
    end
    assign selected[1] = row[1] ^ 8'h12;
    assign selected[2] = row[2] ^ 8'h34;
    assign bytes_out[5] = selected[1];
    assign bytes_out[4] = selected[2];
    assign box.row[1] = x[0] ? row[1] : selected[1];
    assign box.row[2] = x[0] ? row[2] : selected[2];
    assign picked.row[1] = x[1] ? x[15:8] : x[7:0];
    assign picked.row[2] = x[1] ? x[7:0] : x[15:8];
`else
    localparam bit MATCH = P == V && S == O;
    assign flags = ones;
    always_comb begin
        wide[0] = 0;
        wide[3] = 0;
        wide[1:2] = x[3] ? named : '{x[7:0], x[15:8]};
    end
    assign row = bytes_in;
    type_d_array_relay #(.P(P)) u(.in(bytes_in), .out(bytes_out));
    assign selected = vecs_t'(bytes_out);
    assign box = '{default: x[0] ? bytes_in : selected};
    assign picked = '{default: x[1] ? bytes_t'{x[15:8], x[7:0]} : bytes_t'{x[7:0], x[15:8]}};
`endif
    wire [48:0] result = {MATCH, row[1], row[2], bytes_out[5], bytes_out[4],
                          box.row[1], box.row[2]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= 0;
        else y <= result;
    always_ff @(posedge clk) z <= result;
    assign chosen = {picked.row[1], picked.row[2], flags[3], flags[4], wide[1], wide[2]};
endmodule
