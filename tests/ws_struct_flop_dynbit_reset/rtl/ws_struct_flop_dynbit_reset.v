module ws_struct_flop_dynbit_reset (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [11:0] w,
    input  wire [2:0]  k,
    input  wire [1:0]  sel,
    input  wire        s,
    output logic [19:0] o_q
);
    /* verilator lint_off ASCRANGE */
    typedef struct packed {
        logic [0:7] f0;
        logic [5:6][2:0][2:1] f1;
    } q_t;
    q_t q;
    /* verilator lint_on ASCRANGE */

    // partial writes of a struct-flop leaf with an async reset covering every bit; the
    // else branch then writes single bits of the same leaf dynamically, in an if and a case
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q.f0[0 +: 3] <= 3'h2;
            q.f0[3 +: 5] <= 5'h0;
            q.f1[5][0 +: 2] <= 4'hd;
            q.f1[5][2:2] <= 2'h0;
            q.f1[6] <= 6'h1a;
        end else begin
            q.f0[0 +: 3] <= w[2:0];
            q.f0[3 +: 5] <= w[7:3];
            q.f1[5][0 +: 2] <= w[11:8];
            q.f1[5][2:2] <= w[1:0];
            q.f1[6] <= w[5:0];
            if (s) q.f0[k] <= w[11];
            case (sel)
                2'd0: q.f0[k] <= w[10];
                2'd1: q.f1[6][2 -: 2] <= w[9:6];
                default: ;
            endcase
        end

    assign o_q = q;
endmodule
