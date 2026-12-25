module array_casts(
    input logic clk, rst_n,
    input logic [15:0] x,
    output logic [151:0] y, z
);
    typedef logic [7:0] ascending_t [1:2];
    typedef logic [7:0] descending_t [5:4];
    typedef logic [7:0] single_t [0:0];
    typedef logic [15:0] vector_t;
    typedef logic [1:0][7:0] packed_t;
    typedef struct packed { logic [7:0] hi, lo; } item_t;
    typedef struct { logic [3:0] hi, lo; } pair_t;
    typedef pair_t pairs_t [0:1];
    typedef struct packed {logic [3:0] hi, lo;} byte_struct_t;
    typedef byte_struct_t structs_t [1:2];
    typedef enum logic [1:0] {E0, E1, E2, E3} digit_t;
    typedef digit_t [1:0] two_digits_t;
    typedef two_digits_t digit_rows_t [0:1];
    typedef logic [3:0] nibble_pair_t [0:1];
    digit_rows_t to_enum;
    nibble_pair_t from_enum;

    ascending_t asc;
    descending_t desc;
    single_t single;
    pairs_t pairs;
    vector_t v;
    packed_t p;
    ascending_t from_struct;
    structs_t from_vector;
`ifdef VERILATOR
    // IEEE 1800-2023 6.24.3 maps the leftmost array element to the MSBs.
    localparam descending_t K = '{8'h12, 8'h34};
    localparam vector_t C = 16'h1234;
    localparam int BITS = 16;
    assign asc = '{x[15:8], x[7:0]};
    assign desc = '{asc[1], asc[2]};
    assign single = '{x[7:0]};
    assign pairs = '{'{x[15:12], x[11:8]}, '{x[7:4], x[3:0]}};
    assign v = {desc[5], desc[4]};
    assign p = {~x[15:8], x[7:0]};
    assign from_struct = '{x[15:8], x[7:0]};
    assign from_vector = '{x[7:0], x[15:8]};
    localparam ascending_t DIFF_KIND = '{8'h89, 8'hab};
    localparam nibble_pair_t ENUM_BITS = '{4'h9, 4'h6};
    localparam digit_rows_t BITS_ENUM = '{two_digits_t'(4'h6), two_digits_t'(4'h9)};
    assign from_enum = '{x[7:4], x[3:0]};
    assign to_enum[0] = two_digits_t'(x[15:12]);
    assign to_enum[1] = two_digits_t'(x[11:8]);
`else
    localparam descending_t K = descending_t'(16'h1234);
    localparam vector_t C = vector_t'(K);
    localparam int BITS = $bits(descending_t'(16'h5678));
    assign asc = ascending_t'(item_t'(x));
    assign desc = descending_t'(asc);
    assign single = single_t'(x[7:0]);
    assign pairs = pairs_t'(x);
    assign v = vector_t'(desc);
    assign p = packed_t'(ascending_t'({~x[15:8], x[7:0]}));
    assign from_struct = (structs_t'(x));
    assign from_vector = ascending_t'({x[7:0], x[15:8]});
    localparam ascending_t DIFF_KIND = structs_t'(16'h89ab);
    localparam nibble_pair_t ENUM_BITS = digit_rows_t'(8'h96);
    localparam digit_rows_t BITS_ENUM = nibble_pair_t'(8'h69);
    assign from_enum = digit_rows_t'(x[7:0]);
    assign to_enum = nibble_pair_t'(x[15:8]);
`endif

    wire [151:0] result = {8'(BITS), C, K[5], K[4], asc[1], desc[4],
                           single[0], pairs[0].hi, pairs[1].lo, v, p, x[7:0],
                           from_struct[2], from_vector[1], DIFF_KIND[1],
                           from_enum[0], to_enum[0], ENUM_BITS[0], BITS_ENUM[0]};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) z <= result;
endmodule
