interface localparam_width_if #(parameter int C = 2, localparam int L = C + 1,
                                parameter int Z = 3) ();
    logic [L*Z-1:0] x;
endinterface

module package_import_interface_localparam_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    localparam_width_if #(.L(6)) bus();
    assign bus.x = 18'({d, d, 2'b11});

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= 8'($bits(bus.x)) + 8'(bus.x);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
