module array_equality_enum_vector_fail(input logic [7:0] a);
    typedef enum logic [7:0] {A, B} e_t;
    e_t x [0:1]; logic [7:0] y [0:1]; logic z;
    assign x = '{A, B}; assign y = '{a, a}; assign z = x == y;
endmodule
