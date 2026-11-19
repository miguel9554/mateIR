module ws_task_comb_readback (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    output reg  [3:0] q_o,
    output reg  [3:0] q_y,
    output reg  [3:0] q_p
);
    logic [3:0] y;
    logic [3:0] o;
    logic [3:0] z;
    logic [3:0] p;

    // A task's blocking writes are the calling block's writes: a read of the target after the
    // call sees the value the task wrote.
    task automatic wr(input [3:0] v);
        y = v ^ x;
    endtask

    task automatic wp(input [1:0] v);
        z[1:0] = v;
    endtask

    always_comb begin
        y = 4'h0;
        wr(x + 4'd1);
        o = y;
        z = 4'hF;
        wp(x[3:2]);
        p = z;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_o <= 4'h0;
            q_y <= 4'h0;
        end else begin
            q_o <= o;
            q_y <= y;
        end

    always_ff @(posedge clk)
        q_p <= p;
endmodule
