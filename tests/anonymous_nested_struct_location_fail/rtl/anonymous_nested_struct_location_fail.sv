package anonymous_nested_struct_location_pkg;
    typedef struct packed {
        struct packed { logic bit_value; } inner;
    } outer_t;
endpackage

module anonymous_nested_struct_location_fail;
endmodule
