package nested_struct_pkg;
    typedef struct packed {
        struct packed { struct packed { logic [7:0] data; } inner; } outer;
    } packed_t;
    localparam packed_t Seed = 8'h5a;
endpackage

typedef struct {
    struct { struct { logic [7:0] data; } inner; } outer;
} nested_unit_t;

interface nested_struct_if;
    typedef struct packed { struct packed { logic [7:0] data; } inner; } payload_t;
    payload_t payload;
endinterface

module anonymous_nested_struct (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    nested_struct_pkg::packed_t p_d, p_q;
    nested_unit_t u_d, u_q;
    nested_struct_if bus();
    logic [7:0] generated;
    localparam logic [7:0] Seed = nested_struct_pkg::Seed.outer.inner.data;

    if (Seed != 8'h5a) $fatal(1, "unexpected nested package constant");
    if (1) begin : g
        typedef struct packed { struct packed { logic [7:0] data; } inner; } payload_t;
        payload_t payload;
        assign payload.inner.data = d ^ Seed;
        assign generated = payload.inner.data;
    end

    assign bus.payload.inner.data = generated;
    assign p_d.outer.inner.data = bus.payload.inner.data;
    assign u_d.outer.inner.data = d;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            p_q <= '0;
            u_q.outer.inner.data <= '0;
            q <= '0;
        end else begin
            p_q <= p_d;
            u_q <= u_d;
            q <= p_q.outer.inner.data ^ u_q.outer.inner.data;
        end
    end
    always_ff @(posedge clk) q_plain <= p_q.outer.inner.data;
endmodule
