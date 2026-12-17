interface body_struct_if;
    typedef struct packed { logic [2:0] hi; logic lo; } c_t;
    c_t [1:0] d;
endinterface

module iface_body_struct_typedef (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    body_struct_if bus();
    assign bus.d[0].lo = d[0];
    assign bus.d[0].hi = d[3:1];
    assign bus.d[1].lo = d[4];
    assign bus.d[1].hi = d[7:5];
    assign value = {bus.d[0].hi, bus.d[1].lo, bus.d[1].hi, bus.d[0].lo};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
