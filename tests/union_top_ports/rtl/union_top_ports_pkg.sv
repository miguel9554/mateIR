package union_top_ports_pkg;
    typedef union packed {
        logic [12:0] raw;
        logic signed [12:0] value;
    } narrow_t;
    typedef struct packed {
        logic valid;
        narrow_t payload;
    } record_t;
    typedef union packed {
        logic [69:0] raw;
        logic [1:0][34:0] halves;
    } wide_t;
endpackage
