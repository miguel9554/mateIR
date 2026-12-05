// Header localparams (parameter port list): used in a port width and in logic, on an
// internal module and on an external (black-box) module. They are not overridable.
module hl_child #(
    parameter int Depth = 16,
    localparam int Aw = $clog2(Depth),
    int Bw = Aw + 1  // no keyword: inherits localparam
) (
    input  wire          clk,
    input  wire [Aw-1:0] addr,
    input  wire [7:0]    d,
    output logic [7:0]   q
);
  always_ff @(posedge clk) q <= (d ^ {3'b0, addr}) + 8'(Aw) + 8'(Bw);
endmodule

module header_localparam (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [4:0]  addr,
    input  wire [7:0]  din,
    output logic [7:0] q_int,
    output logic [7:0] q_ext
);

  logic [4:0] addr_q;
  logic [7:0] d_q;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      addr_q <= '0;
      d_q    <= '0;
    end else begin
      addr_q <= addr;
      d_q    <= din;
    end
  end

  logic [7:0] int_o;
  logic [7:0] ext_o;

  hl_child #(.Depth(32)) u_int (.clk(clk), .addr(addr_q), .d(d_q), .q(int_o));
  hl_ext   #(.Depth(32)) u_ext (.clk(clk), .addr(addr_q), .d(d_q), .q(ext_o));

  always_ff @(posedge clk) begin
    q_int <= int_o;
    q_ext <= ext_o;
  end

endmodule
