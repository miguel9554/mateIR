module function_formal_unnamed_packed_dims (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q,
    output logic [63:0] q_plain
);
    function automatic logic [15:0] pick(
        input struct packed { logic [3:0] a, b; } [3:0] value,
        input logic [1:0] i
    );
        return {value[2], value[i].a, value[i].b};
    endfunction

    function automatic struct packed { logic [3:0] a, b; } [3:0] update(
        input logic [31:0] value
    );
        update = value;
        update[2] = 8'hff;
    endfunction

    task automatic copy(
        input struct packed { logic [3:0] a, b; } [3:0] value,
        output struct packed { logic [3:0] a, b; } [3:0] result
    );
        result = '0;
        result[2].a = value[1].b;
        result[1] = value[3];
    endtask

    logic [31:0] bits_in, copied;
    assign bits_in = {d, ~d, d ^ 8'h5a, d ^ 8'ha5};
    always_comb copy(bits_in, copied);

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= pick(bits_in, d[1:0]);
    always_ff @(posedge clk) q_plain <= {update(bits_in), copied};
endmodule
