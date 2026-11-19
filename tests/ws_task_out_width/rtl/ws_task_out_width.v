// verilator lint_off WIDTH
module ws_task_out_width (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output reg  [7:0] c_nu,
    output reg  [7:0] c_ns,
    output reg  [3:0] c_wu,
    output reg  [3:0] c_ws
);
    task automatic nu(input [7:0] v, output logic [3:0] o);
        o = v[3:0] ^ 4'h9;
    endtask
    task automatic ns(input [7:0] v, output logic signed [3:0] o);
        o = v[7:4];
    endtask
    task automatic wu(input [7:0] v, output logic [7:0] o);
        o = v + 8'h5B;
    endtask
    task automatic ws(input [7:0] v, output logic signed [7:0] o);
        o = v ^ 8'hA6;
    endtask

    logic        [7:0] cm_nu;
    logic signed [7:0] cm_ns;
    logic        [3:0] cm_wu;
    logic signed [3:0] cm_ws;

    always_comb begin
        nu(a, cm_nu);
        ns(a, cm_ns);
        wu(a, cm_wu);
        ws(a, cm_ws);
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            c_nu <= 8'h0;
            c_ns <= 8'h0;
            c_wu <= 4'h0;
            c_ws <= 4'h0;
        end else begin
            c_nu <= cm_nu;
            c_ns <= cm_ns;
            c_wu <= cm_wu;
            c_ws <= cm_ws;
        end

endmodule
