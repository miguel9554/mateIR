// Functions of a `module automatic` are automatic: keyword-less initialized locals run per call.
module automatic lifetime_module_automatic_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    function logic [7:0] f(input logic [7:0] v);
        int x = 5;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    task t(input logic [7:0] v, output logic [7:0] o);
        logic [7:0] k = 8'd7;
        o = v + k;
    endtask
    logic [7:0] y1, y2, u, w;
    always_comb begin
        y1 = f(a) + f(b);
        t(a, u);
        t(b, w);
        y2 = u ^ w;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
            q_2 <= 8'h00;
        end else begin
            q_1 <= y1;
            q_2 <= y2;
        end
endmodule
