module constant_size_cast_unpacked_fail;
    typedef struct { logic [3:0] h, l; } pair_t;
    localparam logic [7:0] K = 8'(pair_t'{h: 4'h1, l: 4'h2});
endmodule
