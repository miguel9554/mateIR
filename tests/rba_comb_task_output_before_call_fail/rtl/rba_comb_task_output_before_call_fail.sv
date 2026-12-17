// u is assigned by this block (through the task's output formal) after the read.
module rba_comb_task_output_before_call_fail (input logic [7:0] a, output logic [7:0] y);
    task automatic t(input logic [7:0] v, output logic [7:0] o);
        o = v;
    endtask
    logic [7:0] u, w;
    always_comb begin
        w = u + 8'd1;
        t(a, u);
    end
    assign y = w;
endmodule
