module struct_typedef_mismatch (input logic clk, rst_n, input logic [4:0] d, output logic [4:0] q, q_plain);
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

    assign b = d;

    always_comb begin
        a = b;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 5'd0;
        else q <= a;
    always_ff @(posedge clk) q_plain <= a;
endmodule
