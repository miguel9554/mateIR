module function_early_unassigned_read_fail (
    input wire clk,
    input wire rst_n,
    input wire [7:0] a,
    output logic [7:0] y,
    output logic copy_o
);
    function automatic logic [7:0] f(input logic [7:0] a);
        logic [7:0] t;
        if (a[0]) begin
            t = 8'h11;
            return t;
        end
        return t + 8'd1;
    endfunction

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= '0;
        else y <= f(a);

    always_ff @(posedge clk) copy_o <= a[1];
endmodule
