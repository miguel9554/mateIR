module gen_scoped_declarations (
    input logic clk, rst_n, d,
    output logic [7:0] q, q_plain
);
    localparam int SEL = 0;
    logic s;
    assign s = d;

    if (1) begin : g
        localparam int SEL = 2;
        typedef enum logic [1:0] {Idle, Busy} state_t;
        typedef logic [1:0] pair_t;
        typedef struct packed { pair_t bits; state_t state; } storage_t;
        typedef union packed { storage_t fields; logic [3:0] raw; } view_t;

        for (genvar i = 0; i < 2; i++) begin : lane
            storage_t storage;
            view_t view;
            case (SEL)
                0: begin : selected
                    assign storage = '0;
                end
                2: begin : selected
                    for (genvar j = 0; j < 2; j++) begin : bit_lane
                        always_ff @(posedge clk or negedge rst_n)
                            if (!rst_n) storage.bits[j] <= 1'b0;
                            else storage.bits[j] <= d ^ 1'(j);
                    end
                    always_ff @(posedge clk or negedge rst_n)
                        if (!rst_n) storage.state <= Idle;
                        else storage.state <= d ? Busy : Idle;
                end
            endcase
            assign view.fields = storage;
            always_ff @(posedge clk or negedge rst_n)
                if (!rst_n) q[4*i+:4] <= '0;
                else q[4*i+:4] <= view.raw;
        end
    end

    case (2)
        2: begin : g_shadow
            logic s, hold;
            if (1) begin : nested
                always_ff @(posedge clk) begin
                    s <= ~d;
                    hold <= s;
                end
            end
            always_ff @(posedge clk) q_plain[3:0] <= {3'b0, hold};
        end
    endcase

    if (1) begin : sibling
        always_ff @(posedge clk) q_plain[7:4] <= {3'b0, s};
    end
endmodule
