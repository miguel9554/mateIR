module struct_task_output_formal (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in_a,
    input  wire [7:0] in_b,
    output logic [7:0] out_t,
    output logic [7:0] out_v
);

    typedef struct packed {
        logic [3:0] hi;
        logic [3:0] lo;
    } nib_t;

    task automatic split(input logic [7:0] v, output nib_t o);
        o.hi = v[3:0];
        o.lo = v[7:4];
    endtask

    nib_t t;
    logic [7:0] vec;
    always_comb begin
        split(in_a, t);
        split(in_b, vec);
    end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_t <= '0;
        end else begin
            out_t <= t;
        end
    end
    always_ff @(posedge clk) begin
        out_v <= vec;
    end

endmodule
