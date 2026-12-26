interface type_d_enum_bus;
    enum logic [1:0] {A, B} state, copied;
    modport reader(input state, input copied);
    modport writer(input state, output copied);
endinterface

module type_d_enum_bridge(type_d_enum_bus.reader src, type_d_enum_bus.writer dst);
    assign dst.copied = src.state;
endmodule

module type_d_interface_enum(input logic clk, rst_n, input logic [15:0] x,
                             output logic y, z);
    type_d_enum_bus bus();
    assign bus.state[1] = 1'b0;
    assign bus.state[0] = x[0];
    type_d_enum_bridge u(.src(bus), .dst(bus));
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= 0;
        else y <= bus.copied[0] ^ x[1];
    always_ff @(posedge clk) z <= bus.copied[0] ^ x[2];
endmodule
