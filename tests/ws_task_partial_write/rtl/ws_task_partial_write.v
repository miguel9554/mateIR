module ws_task_partial_write (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    input  wire [1:0] k,
    input  wire       s,
    input  wire       b,
    output reg  [3:0] q_y,
    output reg  [3:0] q_z
);
    logic [3:0] y, z, w;

    // module-level partial writes made inside task bodies
    task automatic fill_y_hi;
        y[3:2] = ~x[3:2];
    endtask

    task automatic fill_z;
        z[1:0] = x[1:0];
        z[3:2] = x[3:2] ^ 2'b01;
    endtask

    // the task rewrites a slice already written earlier in the same block (legal overwrite)
    task automatic fill_w;
        w[1:0] = ~x[1:0];
        w[3:2] = x[3:2];
    endtask

    always_comb begin
        w[1:0] = x[1:0];
        fill_w();
    end

    // partial write before the call, the task writes the rest, a branch rewrites a slice
    always_comb begin
        y[1:0] = x[1:0];
        fill_y_hi();
        if (s) y[3:2] = x[3:2];
    end

    // the task writes every slice, a branch does a dynamic-bit write
    always_comb begin
        fill_z();
        if (s) z[k] = b;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_y <= 4'h0;
        else q_y <= y;

    always_ff @(posedge clk) q_z <= z ^ w;
endmodule
