module array_pattern_prefix_enum_fail(input logic [17:0] x);
    typedef enum logic [1:0] {A, B} e_t;
    typedef e_t source_t [0:1]; logic [1:0] q [0:1];
    assign q = source_t'{A, B};
endmodule
