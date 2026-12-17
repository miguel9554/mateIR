module union_enum_member(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef enum logic [7:0] { CSR_X = 8'h33, CSR_Y = 8'h55 } csr_t;
    typedef union packed { logic [7:0] raw; csr_t address; } u_t;
    u_t u, written;
    always_comb begin
        u.raw = d;
        written.address = CSR_X;
        case (u.address)
            CSR_X: result = {written.raw, 8'hff};
            CSR_Y: result = {written.raw, 8'h00};
            default: result = {written.raw, d};
        endcase
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
