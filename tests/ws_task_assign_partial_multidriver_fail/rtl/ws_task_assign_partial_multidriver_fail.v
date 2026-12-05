module ws_task_assign_partial_multidriver_fail(
    input  wire [3:0] a,
    input  wire [1:0] b,
    output logic [3:0] z
);
    task automatic wz;
        z[1:0] = b;
    endtask

    assign z = a;

    always_comb begin
        wz();
    end
endmodule
