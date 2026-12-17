// Output formal `o` only has [3:0] written when the task ends.
module rba_task_output_partial_fail (input logic [3:0] a, output logic [7:0] y);
    task automatic t(input logic [3:0] v, output logic [7:0] o);
        o[3:0] = v;
    endtask
    always_comb begin
        t(a, y);
    end
endmodule
