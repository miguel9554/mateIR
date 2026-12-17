package p;
    function automatic logic [7:0] f(input logic [7:0] v);
        return v ^ Mask;
    endfunction
    localparam logic [7:0] Mask = 8'hFF;
endpackage

module package_import_later_const_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    assign result = p::f(d);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= d;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
