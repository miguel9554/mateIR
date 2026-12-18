module struct_anonymous_decl (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    struct packed { logic [7:0] data; } payload;
    assign payload.data = d;

    function automatic logic [7:0] swap(input logic [7:0] data);
        struct packed { logic [3:0] hi, lo; } local_payload;
        local_payload.hi = data[7:4];
        local_payload.lo = data[3:0];
        return {local_payload.lo, local_payload.hi};
    endfunction

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= swap(payload.data);
    always_ff @(posedge clk) q_plain <= payload.data;
endmodule
