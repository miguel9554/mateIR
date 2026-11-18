// unique0 casez: overlapping items are X, no match is not a violation (default item, else the flop
// keeps its value). The RTL never drives the overlap (s never has bits 3 and 2 both set).

module casez_unique0 (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] raw,
    input  wire [7:0] d,
    output logic [7:0] y_q,
    output logic [7:0] z_q
);
    logic [3:0] s;
    assign s = (raw[3] && raw[2]) ? {2'b10, raw[1:0]} : raw;

    // 0000..0010 match no item: y_q keeps its value.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_q <= 8'h00;
        else begin
            unique0 casez (s)
                4'b1???: y_q <= d;
                4'b?1??: y_q <= ~d;
                4'b0011: y_q <= 8'h33;
            endcase
        end
    end

    // The values no item matches take the default item.
    always_ff @(posedge clk) begin
        unique0 casez (s)
            4'b11??: z_q <= 8'hff;
            4'b?1?1: z_q <= d;
            4'b01?0: z_q <= ~d;
            default: z_q <= 8'h01;
        endcase
    end
endmodule
