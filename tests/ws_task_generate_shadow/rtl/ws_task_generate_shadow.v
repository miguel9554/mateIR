module ws_task_generate_shadow (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    input  wire       a,
    output reg        q_z,
    output reg  [3:0] q_y,
    output reg        q_zl
);
    logic       z;
    logic [3:0] y;
    logic       zl;

    // Declared at module scope: its `z` and `y` are the module's, even when it is called from a
    // generate scope that declares its own `z` and `y`.
    task automatic wr;
        z = a;
        y[1:0] = x[1:0];
        y[3:2] = ~x[3:2];
    endtask

    generate
        if (1) begin : g
            logic       z;
            logic [3:0] y;
            always_comb begin
                y = x;
                z = ~a;
                wr();
                if (x[0]) y[3:2] = 2'b01;
            end
            assign zl = z ^ y[0] ^ y[3];
        end
    endgenerate

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_z  <= 1'b0;
            q_y  <= 4'h0;
            q_zl <= 1'b0;
        end else begin
            q_z  <= z;
            q_y  <= y;
            q_zl <= zl;
        end
endmodule
