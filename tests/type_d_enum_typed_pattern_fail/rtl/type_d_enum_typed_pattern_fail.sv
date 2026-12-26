module type_d_enum_typed_pattern_fail(output logic q);
    typedef enum logic [1:0] {A, B} a_t;
    typedef logic [1:0][0:0] pair_t;
    localparam a_t K = pair_t'{1'b1, 1'b0};
    assign q = K[0];
endmodule
