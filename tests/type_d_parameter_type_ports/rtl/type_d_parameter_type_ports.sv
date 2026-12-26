package type_d_port_types;
    typedef enum logic [1:0] {A, B, C, D} state_t;
    typedef struct packed {state_t state; logic [5:0] data;} packet_t;
    typedef struct {logic [7:0] data;} unpacked_t;
endpackage
module type_d_port_relay #(parameter type T = logic)(input T in, output T out);
    assign out = in;
endmodule
module type_d_parameter_type_ports(input logic clk, rst_n, input logic [15:0] x,
                                    output logic [17:0] y, z);
    import type_d_port_types::*;
    state_t state_in, state_out;
    packet_t packet_in, packet_out;
    unpacked_t raw_in, raw_out;
    assign state_in = x[0] ? A : B;
    assign packet_in = '{state_in, x[7:2]};
    assign raw_in.data = x[15:8];
    type_d_port_relay #(.T(state_t)) u_state(.in(state_in), .out(state_out));
    type_d_port_relay #(.T(packet_t)) u_packet(.in(packet_in), .out(packet_out));
    type_d_port_relay #(.T(unpacked_t)) u_raw(.in(raw_in), .out(raw_out));
    wire [17:0] result = {state_out, packet_out, raw_out.data};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= 0;
        else y <= result;
    always_ff @(posedge clk) z <= result;
endmodule
