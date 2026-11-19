module ws_task_generate_shadow_fail(
    input  wire v,
    output logic z
);
    task automatic wz;
        z = v;
    endtask

    generate
        if (1) begin : g
            logic z;
            always_comb begin
                wz();
            end
            assign z = 1'b0;
        end
    endgenerate
endmodule
