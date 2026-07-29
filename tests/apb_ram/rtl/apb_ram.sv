// APB slave wrapping a behavioral RAM. Zero/one wait-state APB3: PREADY is
// asserted the cycle after PENABLE, registering the RAM read data and the
// ready signal together.
//
// ADDR_WIDTH=14 with a 32-bit (4-byte) word gives 2**14 * 4 = 64KB of
// addressable storage.
module apb_ram #(
    parameter int ADDR_WIDTH = 14,
    parameter int DATA_WIDTH = 32
) (
    input  logic                  PCLK,
    input  logic                  PRESETn,

    input  logic                  PSEL,
    input  logic                  PENABLE,
    input  logic                  PWRITE,
    input  logic [ADDR_WIDTH-1:0] PADDR,
    input  logic [DATA_WIDTH-1:0] PWDATA,
    output logic [DATA_WIDTH-1:0] PRDATA,
    output logic                  PREADY
);

    logic                  ram_we;
    logic [DATA_WIDTH-1:0] ram_rdata;

    assign ram_we = PSEL & PENABLE & PWRITE;

    behavioral_ram #(
        .ADDR_WIDTH(ADDR_WIDTH),
        .DATA_WIDTH(DATA_WIDTH)
    ) u_ram (
        .clk  (PCLK),
        .we   (ram_we),
        .addr (PADDR),
        .wdata(PWDATA),
        .rdata(ram_rdata)
    );

    // Registers both APB outputs; async reset.
    always_ff @(posedge PCLK or negedge PRESETn) begin
        if (!PRESETn) begin
            PRDATA <= '0;
            PREADY <= 1'b0;
        end else begin
            PRDATA <= ram_rdata;
            PREADY <= PSEL & PENABLE;
        end
    end

    // Free-running access counter: same reset domain, but no async reset
    // (sync-reset only), exercising the non-async-reset flop requirement.
    logic [31:0] access_count;
    always_ff @(posedge PCLK) begin
        if (!PRESETn) begin
            access_count <= 32'h0;
        end else if (PSEL & PENABLE) begin
            access_count <= access_count + 32'h1;
        end
    end

endmodule
