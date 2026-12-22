/* verilator lint_off ASCRANGE */
package range_types;
    typedef struct packed {logic [3:0] tag, data;} word_t;
    localparam word_t [7:4] TABLE = 32'hA1B2C3D4;
endpackage

module range_child(input range_types::word_t [1:0] d, output range_types::word_t [1:0] q);
    assign q = {d[1].tag, ~d[1].data, ~d[0].tag, d[0].data};
endmodule

module struct_array_ranges (
    input logic clk, rst_n,
    input logic [31:0] d,
    output logic [31:0] q, plain_q
);
    import range_types::*;
    typedef struct packed {word_t [9:6] words;} packet_t;
    localparam int N = 2;
    localparam word_t [1:0] LOCAL_WORDS = range_types::TABLE[6:5];

    function automatic logic [15:0] constant_copy();
        word_t [4:7] tmp;
        tmp = 32'h728394A5;
        tmp[5:6] = range_types::TABLE[7:6];
        return {tmp[5:6]};
    endfunction
    localparam logic [15:0] COPIED = constant_copy();

    word_t [7:4] src;
    word_t [4:7] asc;
    word_t [3:0] dbg_info, dbg_q, port_result;
    word_t [N-1:0] dbg_int_info;
    packet_t nested;
    logic [15:0] readback;

    assign src = d;
    assign asc = d ^ 32'h15263748;
    assign dbg_int_info = asc[5:6];
    range_child child(.d(src[7:6]), .q(port_result[2:1]));
    assign port_result[3] = src[4];
    assign port_result[0] = src[7];

    always_comb begin
        nested.words[9] = src[7];
        nested.words[8:7] = src[6:5];
        readback = {nested.words[8:7]};
        nested.words[6] = src[4];
        dbg_info[3:2] = nested.words[8:7];
        dbg_info[N-1:0] = dbg_int_info;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            dbg_q <= '0;
            q <= '0;
        end else begin
            dbg_q[3:2] <= dbg_info[3:2];
            dbg_q[N-1:0] <= dbg_info[N-1:0];
            q <= {readback ^ COPIED ^ {dbg_q[3:2]}, dbg_q[1:0]};
        end
    end
    always_ff @(posedge clk)
        plain_q <= {port_result[2:1] ^ LOCAL_WORDS, asc[5:6]};
endmodule
