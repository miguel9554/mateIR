module ws_task_multidriver_fail(
    input  wire v,
    output reg  z
);
    task automatic wz;
        z = v;
    endtask

    always_comb begin
        wz();
    end

    always_comb begin
        wz();
    end
endmodule
