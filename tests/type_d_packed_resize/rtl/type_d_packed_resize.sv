module type_d_packed_resize(input logic clk, rst_n, input logic [15:0] x,
                            output logic [31:0] y, z,
                            output logic [39:0] filled, mixed, argument, constant_argument);
    typedef struct packed {logic [3:0] a, b;} byte_t;
    typedef struct packed {logic [5:0] a, b;} wide_t;
    typedef struct packed {logic [2:0] a, b;} narrow_t;
    typedef enum logic signed [3:0] {NEG = -4'sd3, ZERO = 0} se_t;

    byte_t source;
    wide_t wider, signed_vector_result, signed_enum_result;
    narrow_t narrower;
    se_t signed_enum;
    logic signed [7:0] signed_vector;
    logic signed [11:0] unsigned_struct_result;
    // Past 32 bits a fill literal in a ?: arm takes the target's width (§11.4.11), and a struct
    // formal takes any packed actual, extended by the actual's sign (§13.5).
    typedef struct packed {logic [31:0] h; logic [7:0] l;} long_t;
    function automatic long_t pass(input long_t v);
        return v;
    endfunction
    /* verilator lint_off WIDTH */
    localparam long_t K = pass(-8'sd3);
    long_t from_source;
    assign from_source = source;
    assign filled = x[0] ? '1 : '0;
    assign mixed = x[1] ? from_source : '1;
    assign argument = pass(signed_vector);
    assign constant_argument = K;
    assign source = x[7:0];
    assign wider = source;
    assign narrower = source;
    assign signed_vector = x[15:8];
    assign signed_enum = se_t'(x[11:8]);
    assign signed_vector_result = signed_vector;
    assign signed_enum_result = signed_enum;
    assign unsigned_struct_result = source;
    /* verilator lint_on WIDTH */
    wire [31:0] result = {wider.a[5:2], narrower, signed_vector_result.a[5:2],
                          signed_enum_result.a[5:2], unsigned_struct_result, 2'b00};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= 0;
        else y <= result;
    always_ff @(posedge clk) z <= result;
endmodule
