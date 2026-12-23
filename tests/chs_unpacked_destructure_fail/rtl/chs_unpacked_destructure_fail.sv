module chs_unpacked_destructure_fail(input logic [7:0] a, output logic [7:0] y);
    typedef struct { logic [2:0] first; logic [4:0] last; } payload_t;
    payload_t data;
    assign data.first = a[2:0];
    assign data.last = a[7:3];
    assign {y[2:0], y[7:3]} = data;
endmodule
