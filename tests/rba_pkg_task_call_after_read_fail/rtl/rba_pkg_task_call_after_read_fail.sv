// u is written by the package function call after the read.
module rba_pkg_task_call_after_read_fail (input logic [7:0] a, output logic [7:0] y);
    logic [7:0] u, w;
    always_comb begin
        w = u + 8'd1;
        rba_pkg_task_read_pkg::t(a, u);
    end
    assign y = w;
endmodule
