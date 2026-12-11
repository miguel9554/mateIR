// Golden fixture for mateq queries: two clocks, two async resets, a struct-port child with a
// generate block, a 2-flop synchronizer with logic before it, an RDC pair, a flop without reset,
// an unused signal and a constant signal.
module mateq_domains
    import mateq_domains_pkg::*;
(
    input  wire        clk_a,
    input  wire        clk_b,
    input  wire        rst_a_n,
    input  wire        rst_b_n,
    input  wire [3:0]  data_in,
    input  wire        valid_in,
    input  wire        req_in,
    input  wire        en_in,
    output wire [3:0]  data_out,
    output wire        valid_out,
    output wire        sync_out,
    output wire        rdc_out,
    output wire [3:0]  free_out
);
    // Child lane on clk_a / reset A, struct port.
    beat_t beat_in, beat_out;
    assign beat_in = '{data: data_in, valid: valid_in};
    mq_lane #(.REGISTER(1'b1)) u_lane (
        .clk(clk_a), .rst_n(rst_a_n), .beat_in(beat_in), .beat_out(beat_out)
    );
    assign data_out  = beat_out.data;
    assign valid_out = beat_out.valid;

    // Clock A to clock B: AND before the first synchronizer stage.
    logic req_q;
    always_ff @(posedge clk_a or negedge rst_a_n) begin
        if (!rst_a_n) req_q <= 1'b0;
        else          req_q <= req_in;
    end
    logic req_gated;
    assign req_gated = req_q & en_in;

    logic sync_meta, sync_q;
    always_ff @(posedge clk_b or negedge rst_b_n) begin
        if (!rst_b_n) begin
            sync_meta <= 1'b0;
            sync_q    <= 1'b0;
        end else begin
            sync_meta <= req_gated;
            sync_q    <= sync_meta;
        end
    end
    assign sync_out = sync_q;

    // RDC: reset A flop feeds reset B flop on the same clock.
    logic rdc_src_q, rdc_dst_q;
    always_ff @(posedge clk_a or negedge rst_a_n) begin
        if (!rst_a_n) rdc_src_q <= 1'b0;
        else          rdc_src_q <= data_in[0];
    end
    always_ff @(posedge clk_a or negedge rst_b_n) begin
        if (!rst_b_n) rdc_dst_q <= 1'b0;
        else          rdc_dst_q <= rdc_src_q;
    end
    assign rdc_out = rdc_dst_q;

    // Constant signal feeding logic; unused signal read by nothing.
    logic [3:0] const_sig;
    assign const_sig = 4'h5;
    logic [3:0] unused_sig;
    assign unused_sig = data_in ^ 4'hA;

    // Flop without reset.
    logic [3:0] free_q;
    always_ff @(posedge clk_a) begin
        // ADD (prefix rule) and a GT compare (word-conservative) in one cone, for the traversal goldens.
        free_q <= ((data_in + {3'b0, valid_in}) ^ const_sig) | {3'b0, data_in > 4'd9};
    end
    assign free_out = free_q;
endmodule
