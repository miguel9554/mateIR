module array_cond_enum_vector_fail(input logic [7:0] a);
    typedef enum logic [7:0] {A, B} e_t;
    e_t x [0:1]; logic [7:0] y [0:1], z [0:1];
    assign x = '{A, B}; assign y = '{a, a}; assign z = a[0] ? x : y;
endmodule
