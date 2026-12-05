// A genvar named like a module localparam hides it inside the loop (the genvar
// lives in the nested loop scope); outside the loop the localparam is used.
module shadow_genvar_param (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    localparam i = 5;

    wire [7:0] outer;
    wire [7:0] lo;
    wire [7:0] hi;
    assign outer = a_i + i;

    for (genvar i = 0; i < 2; i = i + 1) begin : g_loop
        wire [7:0] t;
        assign t = (a_i ^ b_i) + i;
        if (i == 0) begin : g_lo
            assign lo = t;
        end else begin : g_hi
            assign hi = t + 8'd10;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {lo, hi};
    end

    always @(posedge clk) begin
        y_o <= {outer, lo ^ hi};
    end
endmodule
