// Behavioral RAM model, not (necessarily) synthesizable: storage is a sparse
// associative array keyed by address rather than a flat memory array, so
// unwritten locations read back as zero without an explicit init loop.
module behavioral_ram #(
    parameter int ADDR_WIDTH = 8,
    parameter int DATA_WIDTH = 32
) (
    input  logic                  clk,
    input  logic                  we,
    input  logic [ADDR_WIDTH-1:0] addr,
    input  logic [DATA_WIDTH-1:0] wdata,
    output logic [DATA_WIDTH-1:0] rdata
);

    logic [DATA_WIDTH-1:0] mem[logic [ADDR_WIDTH-1:0]];

    // Blocking assignment into the associative array: Verilator rejects a
    // dynamically-sized variable as an NBA target (IEEE 1800-2023 6.21), and
    // this model isn't meant to be synthesizable anyway.
    always_ff @(posedge clk) begin
        if (we) begin
            mem[addr] = wdata;
        end
    end

    always_comb begin
        rdata = mem.exists(addr) ? mem[addr] : '0;
    end

endmodule
