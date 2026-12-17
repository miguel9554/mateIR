// The task body writes w; the block reads w before the call.
module rba_task_body_write_fail (input logic [3:0] x, output logic [3:0] y);
    logic [3:0] w, u;
    task automatic fill_w();
        w = x;
    endtask
    always_comb begin
        u = w + 4'd1;
        fill_w();
    end
    assign y = u;
endmodule
