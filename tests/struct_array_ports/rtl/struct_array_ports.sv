package struct_array_ports_pkg;
    typedef enum logic [1:0] {IDLE = 2'b00, BUSY = 2'b10} mode_t;
    typedef struct { mode_t m [2]; } modes_t;
    typedef struct { logic [7:0] lane [2]; } payload_t;
endpackage

interface array_member_if;
    struct_array_ports_pkg::payload_t data;
endinterface

module struct_array_ports_child (
    input struct_array_ports_pkg::payload_t data,
    output logic [7:0] lanes [2]
);
    assign lanes[0] = data.lane[1];
    assign lanes[1] = data.lane[0];
endmodule

module struct_array_ports (
    input logic clk, rst_n,
    input struct_array_ports_pkg::payload_t d,
    output struct_array_ports_pkg::payload_t q,
    output logic [3:0] raw
);
    import struct_array_ports_pkg::*;
    payload_t returned;
    struct_array_ports_child child(.data(d), .lanes(returned.lane));

    array_member_if bus();
    assign bus.data = returned;
    modes_t flags;
    mode_t incoming [2], outgoing [2];
    assign incoming[0] = d.lane[0][0] ? BUSY : IDLE;
    assign incoming[1] = d.lane[1][0] ? IDLE : BUSY;
    assign flags.m = incoming;
    assign outgoing = flags.m;

    for (genvar i = 0; i < 2; i++) begin : gen_storage
        typedef struct {
            struct { struct packed { logic value; } pending; } msip [2];
        } storage_t;
        storage_t field_storage;
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
                field_storage.msip[0].pending.value <= 1'b0;
                field_storage.msip[1].pending.value <= 1'b0;
            end else begin
                field_storage.msip[0].pending.value <= bus.data.lane[0][i];
                field_storage.msip[1].pending.value <= bus.data.lane[1][i];
            end
        end
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) q.lane[i] <= '0;
            else q.lane[i] <= {bus.data.lane[i][7:1], field_storage.msip[i].pending.value};
        end
    end
    always_ff @(posedge clk) raw <= {outgoing[0], outgoing[1]};
endmodule
