module struct_conditional_typedef_mismatch (input logic clk, rst_n, input logic [10:0] d, output logic [4:0] q, q_plain);
    typedef struct packed {
        logic [3:0] x;
        logic y;
    } a_t;

    typedef struct packed {
        logic [3:0] x;
        logic y;
    } b_t;

    a_t a;
    b_t b;
    a_t out_s;

    always_comb begin
        a.x = d[9:6];
        a.y = d[5];
        b.x = d[4:1];
        b.y = d[0];
        out_s = d[10] ? a : b;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 5'd0;
        else q <= out_s;
    always_ff @(posedge clk) q_plain <= out_s;
endmodule
