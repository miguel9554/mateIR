/* verilator lint_off ASCRANGE */
package pat_pkg;
    typedef logic [3:0] nib_t;
    typedef enum logic [1:0] {
        S_IDLE = 2'd0,
        S_RUN  = 2'd1,
        S_WAIT = 2'd2,
        S_DONE = 2'd3
    } state_e;
    typedef struct packed {
        logic       done;
        logic [1:0] code;
    } rsp_t;
endpackage

// Top-level ports of packed-array-of-named-type shapes, in both directions.
module packed_array_top_ports (
    input  wire                   clk,
    input  wire                   rst_n,
    input  pat_pkg::nib_t   [0:1] nib_i,
    input  pat_pkg::state_e [3:0] st_i,
    input  pat_pkg::rsp_t   [3:2] rs_i,
    input  pat_pkg::rsp_t         r1_i,
    output pat_pkg::nib_t   [1:0] nib_q,
    output pat_pkg::state_e [3:0] st_q,
    output pat_pkg::rsp_t   [1:0] rs_q,
    output pat_pkg::rsp_t         r1_q
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            nib_q <= '0;
            st_q  <= '0;
            rs_q  <= '0;
            r1_q  <= '0;
        end else begin
            nib_q[1] <= nib_i[0] ^ 4'h3;
            nib_q[0] <= nib_i[1] + 4'd1;
            st_q[3]  <= st_i[0];
            st_q[2]  <= st_i[1];
            st_q[1]  <= st_i[2];
            st_q[0]  <= st_i[3];
            rs_q[1].done <= rs_i[3].done ^ r1_i.done;
            rs_q[1].code <= rs_i[3].code ^ r1_i.code;
            rs_q[0]      <= rs_i[2];
            r1_q         <= rs_i[3];
        end
    end
endmodule
