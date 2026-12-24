module typedef_integer_packed_dimensions_fail(input logic d, output logic q);
    typedef int integer_t;
    integer_t [3:0] invalid;
endmodule
