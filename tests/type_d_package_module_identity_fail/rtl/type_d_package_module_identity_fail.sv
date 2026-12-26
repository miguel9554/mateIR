// A package and a module may share a name; their types of one name are still two types.
package type_d_package_module_identity_fail;
    typedef struct {logic [3:0] a;} s_t;
endpackage

module type_d_package_module_identity_fail(input logic [7:0] d, output logic [3:0] q);
    typedef struct {logic [7:0] a;} s_t;
    s_t mine;
    type_d_package_module_identity_fail::s_t theirs;
    assign mine.a = d;
    assign theirs = mine;
    assign q = theirs.a;
endmodule
