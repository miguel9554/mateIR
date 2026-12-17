typedef enum logic [2:0] {IDLE=1, GO=5} K;

interface param_go_if #(parameter int GO=3) ();
    logic [GO-1:0] data;
endinterface

interface local_go_if #(localparam int GO=3) ();
    logic [GO-1:0] data;
endinterface

module package_import_enum_param_default_ok #(parameter int GO=3) (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    param_go_if param_bus();
    local_go_if local_bus();
    assign param_bus.data = d[2:0];
    assign local_bus.data = d[5:3];
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= 8'(GO) + 8'(param_bus.data) + 8'(local_bus.data) +
                  8'($bits(param_bus.data)) + 8'($bits(local_bus.data));
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
