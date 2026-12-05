/* verilator lint_off ASCRANGE */
package psp_pkg;
    typedef struct packed {
        logic       done;
        logic [1:0] code;
    } rsp_t;
endpackage

// Struct-typed output computed from a vector.
module psp_gen (
    input  wire [3:0] seed_i,
    output psp_pkg::rsp_t rsp_o
);
    assign rsp_o.done = ^seed_i;
    assign rsp_o.code = seed_i[1:0] ^ seed_i[3:2];
endmodule

// Whole struct input, sums up into a vector.
module psp_one_in (
    input  psp_pkg::rsp_t rsp_i,
    output wire [3:0]     o
);
    assign o = {rsp_i.code, rsp_i.done, rsp_i.done ^ rsp_i.code[0]};
endmodule

// Packed array of structs input.
module psp_arr_in (
    input  psp_pkg::rsp_t [1:0] rsp_i,
    output wire [5:0]           o
);
    assign o = {rsp_i[0], rsp_i[1].code, rsp_i[1].done} ^ 6'h15;
endmodule

// Packed array of structs output.
module psp_arr_out (
    input  wire [5:0]           v_i,
    output psp_pkg::rsp_t [1:0] rsp_o
);
    assign rsp_o[1] = v_i[5:3];
    assign rsp_o[0].done = ~v_i[2];
    assign rsp_o[0].code = v_i[1:0];
endmodule

module packed_struct_array_port_conn (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  din,
    input  wire [0:0]  sel,
    output reg  [5:0]  whole_q,
    output reg  [2:0]  pick_q,
    output reg  [1:0]  code_q,
    output reg  [3:0]  one_q,
    output reg  [5:0]  arr_q,
    output reg  [5:0]  aout_q,
    output reg  [3:0]  aone_q
);
    import psp_pkg::*;

    rsp_t [1:0] x;
    rsp_t [1:0] y;
    wire  [3:0] one_w;
    wire  [5:0] arr_w;
    wire  [3:0] aone_w;

    // ibex shape: child struct output into one element of a parent array
    generate
        for (genvar w = 0; w < 2; w++) begin : g_way
            psp_gen u_gen (
                .seed_i (din[w*4 +: 4]),
                .rsp_o  (x[w])
            );
        end
    endgenerate

    // child struct input fed one element, whole array, struct-array output
    psp_one_in u_one (.rsp_i(x[1]), .o(one_w));
    psp_arr_in u_arr (.rsp_i(x),    .o(arr_w));
    psp_arr_out u_aout (.v_i(din[5:0]), .rsp_o(y));
    psp_one_in u_aone (.rsp_i(y[0]), .o(aone_w));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            whole_q <= 6'd0;
            pick_q  <= 3'd0;
            code_q  <= 2'd0;
            one_q   <= 4'd0;
        end else begin
            whole_q <= x;
            pick_q  <= x[sel];
            code_q  <= x[0].code;
            one_q   <= one_w;
        end
    end

    always_ff @(posedge clk) begin
        arr_q   <= arr_w;
        aout_q  <= y;
        aone_q  <= aone_w;
    end
endmodule
