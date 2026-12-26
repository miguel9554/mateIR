module type_d_const_default_width_fail(input logic clk);
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef logic [7:0] row_t [2];
    typedef logic [3:0] src_t [2];
    typedef struct {row_t row;} box_t;
    localparam src_t source = '{4'h1, 4'h2};
    localparam box_t b = '{default: source};
endmodule
