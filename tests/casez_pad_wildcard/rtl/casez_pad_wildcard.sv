/* verilator lint_off WIDTHXZEXPAND */
// A casez literal whose leftmost digit is ? or z is padded with ? up to its width
// (IEEE 1800-2023 5.7.1): 8'b?1 is 8'b???????1, and 12'h?3 is 12'h??3. An unsized one is padded
// up to the case's context width, not 32 bits: in the 66- and 40-bit casez, 'b?1? leaves every
// bit but bit 1 a wildcard.

module casez_pad_wildcard (
    input  wire         clk,
    input  wire         rst_n,
    input  wire  [7:0]  a,
    input  wire  [11:0] b,
    input  wire  [7:0]  d,
    input  wire  [65:0] e,
    input  wire  [39:0] f,
    output logic [7:0]  y_q,
    output logic [7:0]  z_q,
    output logic [7:0]  w_q,
    output logic [7:0]  u_q,
    output logic [7:0]  v_q
);
    logic [7:0] y, z, u, v;

    always_comb begin
        casez (a)
            8'b?1:   y = d;
            8'bz10:  y = ~d;
            8'b?100: y = 8'h44;
            default: y = 8'h00;
        endcase
    end

    always_comb begin
        casez (b)
            12'h?3:  z = d;
            12'h?5?: z = ~d;
            default: z = 8'h21;
        endcase
    end

    always_comb begin
        casez (e)
            'b?1?:   u = d;
            'h?4:    u = ~d;
            default: u = 8'h5a;
        endcase
    end

    always_comb begin
        casez (f)
            'b?1?:   v = d;
            'bz00:   v = ~d;
            default: v = 8'h11;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y_q <= 8'h00;
            z_q <= 8'h00;
            u_q <= 8'h00;
            v_q <= 8'h00;
        end else begin
            y_q <= y;
            z_q <= z;
            u_q <= u;
            v_q <= v;
        end
    end

    always_ff @(posedge clk) w_q <= y ^ z;
endmodule
