module struct_array_members (
    input logic clk, rst_n, pick,
    input logic [7:0] d,
    output logic [31:0] q, raw
);
    typedef logic [3:0] nibble_row_t [4:3];
    typedef struct packed { logic [2:0] hi; logic lo; } packed_t;
    typedef struct {
        logic [3:0] a [2], b;
        logic [3:0] one [1];
        nibble_row_t m [2];
        packed_t p [3:2];
        struct { logic [3:0] value; } u [2:3];
    } payload_t;
    payload_t next_value, reset_state, clocked_state, state [2];
    logic [3:0] copied [2];

    always_comb begin
        for (int i = 0; i < 2; i++) begin
            next_value.a[i] = i == 0 ? d[7:4] : d[3:0];
            next_value.m[i][4] = i == 0 ? d[7:4] : d[3:0];
            next_value.m[i][3] = i == 0 ? ~d[7:4] : ~d[3:0];
        end
        next_value.a[0][2] = d[0];
        next_value.b = d[7:4];
        next_value.one[0] = d[3:0];
        next_value.p[3] = packed_t'(d[7:4]);
        next_value.p[2] = packed_t'(d[3:0]);
        next_value.u[2].value = d[7:4];
        next_value.u[3].value = d[3:0];
    end
    assign copied = next_value.a;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) reset_state <= '{default: '0};
        else reset_state <= next_value;
    end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) clocked_state <= '{b: 4'h7, default: '0};
        else clocked_state <= next_value;
    end
    assign state[0] = reset_state;
    assign state[1] = clocked_state;

    logic [31:0] result;
    assign result = {state[pick].a[pick], state[0].b, state[0].one[0],
                     state[0].m[0][4], state[0].m[1][3], state[0].p[3],
                     state[0].u[3].value, copied[0]};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= result;
    end
    always_ff @(posedge clk) raw <= result;
endmodule
