module int_param_array_values #(parameter int A[2] = '{1, 2}) (
    output logic [63:0] values
);
    assign values = {A[1], A[0]};
endmodule

module int_assignment_pattern_param_array (
    input logic clk,
    input logic rst_n,
    input logic x,
    output logic [31:0] constant_bits,
    output logic [31:0] runtime_bits,
    output logic [63:0] parameter_bits
);
    localparam int CONSTANT_PATTERN = '{default: 1'b1};
    localparam logic signed [31:0] OVERRIDE_VALUES[2] = '{32'shfedc_ba98, 32'sh1234_5678};

    int runtime_pattern;
    always_comb runtime_pattern = '{default: x};

    logic [63:0] override_bits;
    int_param_array_values #(.A(OVERRIDE_VALUES)) u_values (.values(override_bits));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            constant_bits <= '0;
            runtime_bits <= '0;
        end else begin
            constant_bits <= CONSTANT_PATTERN;
            runtime_bits <= runtime_pattern;
        end
    end

    always_ff @(posedge clk) parameter_bits <= override_bits;
endmodule
