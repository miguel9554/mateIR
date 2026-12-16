module flop_decl_shapes (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] in_a,
    input  logic [7:0] in_b,
    input  logic       sel,
    output logic [7:0] o_arr,
    output logic [8:0] o_sarr,
    output logic [8:0] o_parr,
    output logic [8:0] o_mem
);
    typedef struct {
        logic [7:0] d;
        logic       v;
    } elem_t;

    typedef struct packed {
        logic [7:0] d;
        logic       v;
    } pelem_t;

    // Plain flop array, array of unpacked structs, array of packed structs.
    logic [7:0] arr   [0:2];
    elem_t      sarr  [0:1];
    pelem_t     parr  [1:0];

    // Interface whose member is an unpacked array.
    arr_member_if mem();
    assign mem.data[0] = in_a;
    assign mem.data[1] = in_b;
    assign mem.valid   = sel;

    logic [7:0] mem_q;
    logic       mem_v_q;

    // With async reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            arr[0]    <= 8'h0;
            arr[1]    <= 8'h0;
            arr[2]    <= 8'h0;
            sarr[0].d <= 8'h0;
            sarr[0].v <= 1'b0;
            sarr[1].d <= 8'h0;
            sarr[1].v <= 1'b0;
            mem_q     <= 8'h0;
            mem_v_q   <= 1'b0;
        end else begin
            arr[0]    <= in_a;
            arr[1]    <= arr[0] ^ in_b;
            arr[2]    <= arr[1] + 8'h1;
            sarr[0].d <= in_a;
            sarr[0].v <= sel;
            sarr[1].d <= sarr[0].d + in_b;
            sarr[1].v <= sarr[0].v ^ sel;
            mem_q     <= mem.data[0] + mem.data[1];
            mem_v_q   <= mem.valid;
        end
    end

    // Without async reset.
    always_ff @(posedge clk) begin
        parr[0] <= {in_b, sel};
        parr[1] <= {parr[0].d, ~parr[0].v};
    end

    assign o_arr  = arr[2];
    assign o_sarr = {sarr[1].d, sarr[1].v};
    assign o_parr = parr[1];
    assign o_mem  = {mem_q, mem_v_q};
endmodule
