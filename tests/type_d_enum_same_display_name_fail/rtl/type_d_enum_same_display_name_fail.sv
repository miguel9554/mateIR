package first;
    typedef enum logic [1:0] {A, B} state_t;
endpackage
package second;
    typedef enum logic [1:0] {A, B} state_t;
endpackage
module type_d_enum_same_display_name_fail(input logic d);
    first::state_t a;
    second::state_t b;
    assign b = second::A;
    assign a = b;
endmodule
