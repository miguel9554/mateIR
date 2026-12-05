// unique casez with overlapping items: the values two branches both match are X. The RTL never
// drives the overlap (s never has bits 3 and 2 both set), so the result is defined.

module casez_unique_overlap (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [3:0] raw,
    input  wire  [7:0] d,
    output logic [7:0] y_q,
    output logic [7:0] z_q,
    output logic [7:0] w_q
);
    logic [3:0] s;
    logic [7:0] y, z;

    assign s = (raw[3] && raw[2]) ? {2'b10, raw[1:0]} : raw;

    // Covers every value: no default.
    always_comb begin
        unique casez (s)
            4'b1???: y = d;
            4'b?1??: y = ~d;
            4'b00??: y = 8'h5a;
        endcase
    end

    // With a default for the values no item matches (1000..1011 are not matched either).
    always_comb begin
        unique casez (s)
            4'b11??: z = 8'hff;
            4'b?1?1: z = d;
            4'b01?0: z = ~d;
            4'b0011: z = 8'h33;
            default: z = 8'h01;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y_q <= 8'h00;
            z_q <= 8'h00;
        end else begin
            y_q <= y;
            z_q <= z;
        end
    end

    always_ff @(posedge clk) w_q <= y ^ z;
endmodule
