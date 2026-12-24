module module_instance_array_fail(
    input logic clk, rst_n,
    input logic [15:0] d,
    output logic [15:0] q, q_plain
);
    logic [15:0] w;
    array_inverter u [0:1] (.i(d), .o(w));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= w;
    always_ff @(posedge clk) q_plain <= d;
endmodule

module array_inverter(input logic [7:0] i, output logic [7:0] o);
    assign o = ~i;
endmodule
