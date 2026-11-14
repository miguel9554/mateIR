// A function-local variable and a generate-local signal named like a
// module-level enum member hide the member in their own scope; outside, the
// enum constant is used.
module shadow_enum_by_local (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [15:0] y_arst_o,
    output reg  [15:0] y_o
);
    typedef enum logic [2:0] {RUN = 3'd1, DONE = 3'd2, IDLE = 3'd7} st_t;

    function automatic [7:0] f(input [7:0] x);
        logic [7:0] IDLE;
        begin
            IDLE = x + 8'd1;
            f = IDLE ^ 8'h5a;
        end
    endfunction

    wire [7:0] outer;
    wire [7:0] from_func;
    wire [7:0] from_gen;
    assign outer = (st_t'(a_i[2:0]) == IDLE) ? b_i : (st_t'(a_i[2:0]) == DONE) ? a_i : a_i ^ b_i;
    assign from_func = (st_t'(b_i[2:0]) == IDLE) ? 8'h11 : f(b_i);

    for (genvar i = 0; i < 1; i = i + 1) begin : g_shadow
        wire [7:0] IDLE;
        assign IDLE = a_i & b_i;
        assign from_gen = (st_t'(b_i[2:0]) == RUN) ? 8'h22 : IDLE + 8'd1;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 16'h0000;
        else        y_arst_o <= {outer, from_func};
    end

    always @(posedge clk) begin
        y_o <= {from_gen, outer};
    end
endmodule
