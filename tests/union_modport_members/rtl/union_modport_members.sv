interface union_view_if;
    typedef struct packed { logic [3:0] hi, lo; } halves_t;
    typedef union packed { logic [7:0] raw; halves_t halves; } byte_view_t;
    byte_view_t src, dst;
    modport worker(input src, output dst);
endinterface

module union_modport_worker(union_view_if.worker bus);
    assign bus.dst.halves.hi = bus.src.halves.lo;
    assign bus.dst.halves.lo = bus.src.halves.hi;
endmodule

module union_modport_members(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    union_view_if bus();
    union_modport_worker worker(.bus(bus));
    assign bus.src.raw = d;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {bus.dst.raw, bus.src.raw};
    always_ff @(posedge clk) q_plain <= {bus.src.raw, bus.dst.raw};
endmodule
