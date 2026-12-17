// Functions of a `package automatic` are automatic.
module lifetime_package_automatic_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1
);
    logic [7:0] y1;
    always_comb y1 = lifetime_pkg_auto_pkg_s3::g(a) + lifetime_pkg_auto_pkg_s3::g(b);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
        end else begin
            q_1 <= y1;
        end
endmodule
