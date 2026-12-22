// Part-select write to a whole packed struct.
module struct_whole_part_select_write (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] in,
    input  logic [7:0]  x,
    output logic [31:0] o,
    output logic [31:0] q,
    output logic [31:0] plain_q
);
    typedef struct packed { logic [15:0] a; logic [15:0] b; } st_t;
    st_t sp;
    always_comb begin
        sp = in;
        sp[23:16] = x;
    end
    assign o = sp;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= sp;

    always_ff @(posedge clk) plain_q <= sp;
endmodule
