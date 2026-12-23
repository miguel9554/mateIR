module struct_whole_dynamic_select_write (
    input logic clk, rst_n,
    input logic [31:0] in,
    input logic [4:0] k,
    input logic x,
    output logic [31:0] q, q_plain
);
    typedef struct packed { logic [15:0] a; logic [15:0] b; } st_t;
    st_t sp;
    always_comb begin
        sp = in;
        sp[k] = x;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= sp;
    always_ff @(posedge clk) q_plain <= sp;
endmodule
