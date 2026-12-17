interface copy_struct_if #(parameter int W = 6);
    typedef struct packed { logic valid; logic [W-1:0] data; } payload_t;
    payload_t payload;
    modport reader(input payload);
    modport writer(output payload);
endinterface

module copy_struct_leaf(copy_struct_if.reader src, copy_struct_if.writer dst);
    assign dst.payload = src.payload;
endmodule

module iface_struct_equal_params (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, raw
);
    copy_struct_if a();
    copy_struct_if #(.W(6)) b();
    copy_struct_if #(6) c();
    assign a.payload = d[6:0];
    assign b.payload = a.payload;
    copy_struct_leaf u(.src(b), .dst(c));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= {1'b0, b.payload};
    end
    always_ff @(posedge clk) raw <= {1'b0, c.payload};
endmodule
