module struct_port_decl_phase2_fail (
    input wire clk,
    input wire rst_n,
    input struct packed { logic [7:0] data; } in_s,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= in_s.data;
    always_ff @(posedge clk) q_plain <= in_s.data;
endmodule
