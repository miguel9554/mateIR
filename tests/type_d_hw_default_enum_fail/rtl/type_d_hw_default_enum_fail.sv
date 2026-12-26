module type_d_hw_default_enum_fail(input logic clk);
    typedef enum logic [7:0] {A, B} a_t;
    typedef enum logic [7:0] {C, D} b_t;
    typedef a_t row_t [2];
    typedef b_t src_t [2];
    typedef struct {row_t row;} box_t;
    src_t source;
    assign source = '{C, D};
    box_t b;
    assign b = '{default: source};
endmodule
