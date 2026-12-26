module type_d_hw_default_count_fail(input logic clk);
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef logic [7:0] row_t [2];
    typedef logic [7:0] src_t [3];
    typedef struct {row_t row;} box_t;
    src_t source;
    assign source = '{8'h1, 8'h2, 8'h3};
    box_t b;
    assign b = '{default: source};
endmodule
