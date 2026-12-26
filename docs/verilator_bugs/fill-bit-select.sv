module repro;
    logic [7:0] a = 8'h02;
    initial begin
        $display("fill=%b index1=%b index7=%b", a['1], a[1], a[7]);
        $finish;
    end
endmodule
