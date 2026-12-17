interface local_enum_a #(parameter int W = 3);
    typedef enum logic [W-1:0] { IDLE = 0, ACTIVE = 5 } state_t;
    localparam state_t ON_STATE = ACTIVE;
    localparam type payload_t = struct packed { logic valid; state_t state; };
    payload_t payload;
    modport reader(input payload);
endinterface

interface local_enum_b;
    typedef enum logic [2:0] { IDLE = 1, ACTIVE = 3 } state_t;
    localparam state_t ON_STATE = ACTIVE;
    logic [2:0] data;
    modport reader(input data);
endinterface

module local_enum_leaf(local_enum_a.reader a, local_enum_b.reader b, output logic [7:0] value);
    assign value = {a.payload.valid, a.payload.state, a.ON_STATE, 1'b0} ^
                   {2'b0, b.data, b.ON_STATE};
endmodule

module iface_body_enum_type (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    local_enum_a a();
    local_enum_b b();
    logic [7:0] value;
    assign a.payload = d[3:0];
    assign b.data = d[6:4];
    local_enum_leaf u(.a(a), .b(b), .value(value));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
