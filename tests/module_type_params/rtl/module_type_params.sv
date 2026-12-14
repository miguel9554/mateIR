module type_param_vector #(
    parameter int WIDTH = 4,
    localparam int DEFAULT_WIDTH = WIDTH,
    parameter type T = logic signed [DEFAULT_WIDTH-1:0], U = T,
    parameter int TYPE_BITS = $bits(U)
) (
    input  logic clk,
    input  logic rst_n,
    input  U d,
    output logic [TYPE_BITS-1:0] q,
    output logic [15:0] extended
);
    U stored;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            stored <= U'('0);
        else
            stored <= d;
    end

    assign q = stored;
    assign extended = 16'(stored);
endmodule

module type_param_payload_leaf #(
    parameter type T
) (
    input  T [1:0] pairs,
    output logic [3:0] tag
);
    assign tag = pairs[1].tag ^ pairs[0].tag;
endmodule

module type_param_payload #(
    parameter type T
) (
    input  T [1:0] pairs,
    output logic [3:0] tag
);
    if ($bits(T) == 8) begin : g_payload
        type_param_payload_leaf #(.T(T)) u_leaf (.pairs(pairs), .tag(tag));
    end else begin : g_other
        assign tag = '0;
    end
endmodule

module module_type_params (
    input  logic clk,
    input  logic rst_n,
    input  logic [15:0] din,
    output logic [4:0] default_q,
    output logic [6:0] override_q,
    output logic [15:0] default_extended_q,
    output logic [15:0] override_extended_q,
    output logic [3:0] tag_q,
    output logic iface_q
);
    logic [15:0] default_extended;
    logic [15:0] override_extended;
    logic [3:0] tag;
    logic iface_result;
    type_param_if in_if[0:1]();

    type_param_vector #(.WIDTH(5), .T()) u_default (
        .clk, .rst_n, .d(din[4:0]), .q(default_q), .extended(default_extended)
    );
    type_param_vector #(.T(logic [6:0])) u_override (
        .clk, .rst_n, .d(din[6:0]), .q(override_q), .extended(override_extended)
    );
    type_param_payload #(.T(type_params_pkg::payload_t)) u_payload (
        .pairs(din), .tag(tag)
    );
    assign in_if[0].value = din[0];
    assign in_if[1].value = din[1];
    type_param_if_child u_iface (.in_if(in_if), .result(iface_result));

    always_ff @(posedge clk) begin
        default_extended_q  <= default_extended;
        override_extended_q <= override_extended;
        tag_q <= tag;
        iface_q <= iface_result;
    end
endmodule
