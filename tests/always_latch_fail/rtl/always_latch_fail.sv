module always_latch_fail (input logic en, input logic [7:0] a, output logic [7:0] y);
    always_latch
        if (en) y = a;
endmodule
