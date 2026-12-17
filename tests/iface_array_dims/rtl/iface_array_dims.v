// Interface instance arrays: descending ranges (busd[3:0], busn[5:4]) and a two-dimensional one (bus2[2][3]).
// The VCD has one scope per element (busd[3] .. busd[0], busn[5], busn[4], bus2[0][0] .. bus2[1][2]), each with its members
// and parameters. Verilator rejects multidimensional interface instances, so under VERILATOR bus2 is a one-dimensional
// array of the six elements (index i*3+j): the two tools then differ in the bus2 scopes only (written exception in
// tests/dpi_replay_exceptions.cfg).
`ifdef VERILATOR
`define B2(I, J) bus2[(I) * 3 + (J)]
`else
`define B2(I, J) bus2[I][J]
`endif
module iface_array_dims (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] in_a,
    input  logic [7:0] in_b,
    input  logic       sel,
    output logic [7:0] sum,
    output logic [7:0] picked,
    output logic       any_valid,
    output logic [53:0] bus2_snapshot
);
    arr_if #(.W(8)) busd[3:0]();
    arr_if #(.W(8)) busn[5:4]();
`ifdef VERILATOR
    arr_if #(.W(8)) bus2[6]();
`else
    arr_if #(.W(8)) bus2[2][3]();
`endif

    assign busd[3].data  = in_a + 8'h11;
    assign busd[3].valid = in_a[5];
    assign busd[2].data  = in_b - 8'h22;
    assign busd[2].valid = in_b[6];
    assign busd[1].data  = in_a & in_b;
    assign busd[1].valid = in_a[7];
    assign busd[0].data  = in_a | in_b;
    assign busd[0].valid = in_b[7];
    assign busn[5].data  = in_a ^ in_b;
    assign busn[5].valid = in_a[1];
    assign busn[4].data  = ~in_a;
    assign busn[4].valid = in_b[2];

    assign `B2(0, 0).data  = in_a;
    assign `B2(0, 0).valid = in_a != 8'h0;
    assign `B2(0, 1).data  = in_b;
    assign `B2(0, 1).valid = in_b[0];
    assign `B2(0, 2).data  = in_a ^ 8'h3C;
    assign `B2(0, 2).valid = in_a[3];
    assign `B2(1, 0).data  = in_b ^ 8'hC3;
    assign `B2(1, 0).valid = in_b[4];
    assign `B2(1, 1).data  = in_a + in_b;
    assign `B2(1, 1).valid = in_a[4] ^ in_b[5];
    assign `B2(1, 2).data  = in_a - in_b;
    assign `B2(1, 2).valid = in_b[1];

    assign bus2_snapshot = {
        `B2(0, 0).data, `B2(0, 0).valid, `B2(0, 1).data, `B2(0, 1).valid,
        `B2(0, 2).data, `B2(0, 2).valid, `B2(1, 0).data, `B2(1, 0).valid,
        `B2(1, 1).data, `B2(1, 1).valid, `B2(1, 2).data, `B2(1, 2).valid
    };

    logic [7:0] sum_q;
    logic [7:0] picked_q;
    logic       any_valid_q;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            sum_q       <= '0;
            any_valid_q <= 1'b0;
        end else begin
            sum_q       <= busd[3].data + busd[0].data + busn[5].data + `B2(0, 0).data + `B2(1, 2).data;
            any_valid_q <= busd[2].valid | busd[1].valid | busn[4].valid | `B2(0, 1).valid | `B2(1, 1).valid;
        end
    end

    always_ff @(posedge clk) begin
        picked_q <= sel ? busn[4].data : (sel ? busd[2].data : `B2(1, 0).data);
    end

    assign sum       = sum_q;
    assign picked    = picked_q;
    assign any_valid = any_valid_q;
endmodule
