`define FF_POS_RESET(Q, D, CLK, RST) \
    always_ff @(posedge (CLK) or posedge ((RST))) begin \
        if (RST) Q <= '0; \
        else     Q <= D; \
    end

module event_parenthesized (
    input logic clk, rst_n, rst, d,
    output logic neg_q, pos_q, plain_q
);
    always_ff @(posedge ((clk)) or negedge ((rst_n))) begin
        if (!rst_n) neg_q <= '0;
        else        neg_q <= d;
    end

    `FF_POS_RESET(pos_q, d, clk, rst)

    always_ff @(posedge (clk)) plain_q <= d;
endmodule

`undef FF_POS_RESET
