module union_generate(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    logic [15:0] value;
    for (genvar g = 0; g < 2; g++) begin : lane
        localparam int HALF = g + 3;
        typedef struct packed {
            logic [7-HALF:0] hi;
            logic [HALF-1:0] lo;
        } halves_t;
        typedef union packed { logic [7:0] raw; halves_t halves; } byte_view_t;
        byte_view_t u;
        assign u.raw = g == 0 ? d : ~d;
        assign value[g*8 +: 8] = {u.halves.lo, u.halves.hi};
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= value;
    always_ff @(posedge clk) q_plain <= {value[7:0], value[15:8]};
endmodule
