// The top domain's source names an instance that is not an external module
// instance: only an external instance's output can be a clock source.
module plain (input logic clk, input logic d, output logic q, output logic o);
    assign o = d;
    always_ff @(posedge clk) q <= d;
endmodule
module domains_source_not_external_instance_fail (input logic clk, input logic dg, output logic qg);
    logic en_q;
    plain w (.clk(clk), .d(dg), .q(qg), .o(en_q));
endmodule
