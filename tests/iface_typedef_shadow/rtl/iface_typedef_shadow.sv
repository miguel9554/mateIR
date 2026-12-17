interface typedef_shadow_if;
    typedef logic [4:0] data_t;
    data_t data;
endinterface

module iface_typedef_shadow (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    logic [7:0] value;
    typedef logic [2:0] data_t;
    data_t narrow;
    typedef_shadow_if bus();
    assign narrow = d[7:5];
    assign bus.data = d[4:0];
    assign value = {narrow, bus.data};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= value;
    end
    always_ff @(posedge clk) raw <= value;
endmodule
