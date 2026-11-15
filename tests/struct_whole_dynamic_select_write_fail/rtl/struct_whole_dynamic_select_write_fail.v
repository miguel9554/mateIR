module struct_whole_dynamic_select_write_fail (
    input wire [31:0] in,
    input wire [4:0] k,
    input wire x,
    output wire [31:0] o
);
    typedef struct packed { logic [15:0] a; logic [15:0] b; } st_t;
    st_t sp;
    always_comb begin
        sp = in;
        sp[k] = x;
    end
    assign o = sp;
endmodule
