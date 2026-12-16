// Package constants of unpacked struct type: a whole constant and a nested default: one.
package unpacked_struct_ops2_pkg;
    typedef struct {
        logic [7:0] x;
        logic [3:0] y;
    } pt_t;

    typedef struct {
        pt_t         p;
        logic [15:0] w;
        logic        z;
    } big_t;

    // The same 12 bits as pt_t in another order, and a packed struct of 12 bits.
    typedef struct {
        logic signed [3:0] hi;
        logic [7:0]        lo;
    } rev_t;

    typedef struct packed {
        logic [4:0] f;
        logic [6:0] g;
    } pk_t;

    typedef logic [11:0]        u12_t;
    typedef logic signed [11:0] s12_t;

    localparam pt_t  PKG_C = '{x: 8'hA5, y: 4'h7};
`ifdef VERILATOR
    // '{default: '1} on nested structs is not all-ones here; the explicit all-ones value.
    localparam big_t PKG_B = '{p: '{x: 8'hFF, y: 4'hF}, w: 16'hFFFF, z: 1'b1};
`else
    localparam big_t PKG_B = '{default: '1};
`endif
endpackage
