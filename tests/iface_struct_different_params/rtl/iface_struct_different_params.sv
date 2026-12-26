interface diff_struct_if #(parameter int W = 8);
    typedef struct packed { logic valid; logic [W-1:0] data; } payload_t;
    payload_t payload;
endinterface

module iface_struct_different_params(input logic clk, rst_n, input logic [8:0] d, output logic [5:0] q, q_plain);
    diff_struct_if a();
    diff_struct_if #(5) b();
    assign a.payload = d;
    /* verilator lint_off WIDTHTRUNC */
    assign b.payload = a.payload;

    /* verilator lint_on WIDTHTRUNC */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 6'd0;
        else q <= b.payload;
    always_ff @(posedge clk) q_plain <= b.payload;
endmodule
